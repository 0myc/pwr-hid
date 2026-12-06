#include <NimBLEDevice.h>
#include <NimBLEHIDDevice.h>
#include <esp_wifi.h>

#define TARGET_REMOTE_MAC "a4:c1:38:a8:c3:b9"

// Пользовательский коллбэк для кнопки питания (Power)
typedef void (*PowerButtonCallback)();
static PowerButtonCallback userPowerCallback = nullptr;

void setPowerButtonCallback(PowerButtonCallback cb) {
    userPowerCallback = cb;
}

static NimBLEHIDDevice* pHidServer = nullptr;
static NimBLECharacteristic* pInputKeyboard = nullptr;
static NimBLECharacteristic* pInputMedia = nullptr;
static NimBLECharacteristic* pInputMouse = nullptr;
static bool clientConnected = false;

static NimBLEClient* pUr02Client = nullptr;
static NimBLEAdvertisedDevice* advDevice = nullptr;
static volatile bool doConnectUr02 = false;

static unsigned long lastFailTime = 0;
static unsigned long scanTimer = 0;
static bool isScanPaused = false;
static const uint32_t SCAN_DURATION_MS = 3000;
static const uint32_t SCAN_PAUSE_MS = 7000;

const uint8_t hidReportMap[] = {
    0x05, 0x01, 0x09, 0x06, 0xA1, 0x01, 0x85, 0x01,
    0x05, 0x07, 0x19, 0xE0, 0x29, 0xE7, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x08, 0x81, 0x02,
    0x95, 0x01, 0x75, 0x08, 0x81, 0x01,
    0x95, 0x06, 0x75, 0x08, 0x15, 0x00, 0x25, 0x65, 0x05, 0x07, 0x19, 0x00, 0x29, 0x65, 0x81, 0x00,
    0xC0,
    0x05, 0x0C, 0x09, 0x01, 0xA1, 0x01, 0x85, 0x02,
    0x19, 0x00, 0x2A, 0xFF, 0x03, 0x15, 0x00, 0x26, 0xFF, 0x03, 0x95, 0x01, 0x75, 0x10, 0x81, 0x00,
    0xC0,
    0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x85, 0x03,
    0x09, 0x01, 0xA1, 0x00,
    0x05, 0x09, 0x19, 0x01, 0x29, 0x03, 0x15, 0x00, 0x25, 0x01, 0x95, 0x03, 0x75, 0x01, 0x81, 0x02,
    0x95, 0x01, 0x75, 0x05, 0x81, 0x01,
    0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x09, 0x38, 0x15, 0x81, 0x25, 0x7F, 0x75, 0x08, 0x95, 0x03, 0x81, 0x06,
    0xC0, 0xC0
};

void startFastScan() {
    NimBLEScan* pScan = NimBLEDevice::getScan();
    if (pScan->isScanning()) return;
    pScan->setActiveScan(true);
    pScan->setInterval(16);
    pScan->setWindow(16);
    pScan->setDuplicateFilter(false);
    pScan->start(0, false);
    scanTimer = millis();
    isScanPaused = false;
}

class ServerCallbacks : public NimBLEServerCallbacks {
    void onConnect(NimBLEServer* pServer, NimBLEConnInfo& connInfo) override {
        clientConnected = true;
    }
    void onDisconnect(NimBLEServer* pServer, NimBLEConnInfo& connInfo, int reason) override {
        clientConnected = false;
        NimBLEDevice::startAdvertising();
    }
};

void ur02NotifyCallback(NimBLERemoteCharacteristic* pChar, uint8_t* pData, size_t length, bool isNotify) {
    Serial.printf("[Уведомление] Длина: %d, Байты: ", length);
    for(size_t i = 0; i < length; i++) {
        Serial.printf("0x%02X ", pData[i]);
    }
    Serial.println();

    bool isPowerButton = false;
    if (length == 2 && pData[0] == 0x30 && pData[1] == 0x30) {
        isPowerButton = true;
    } else if (length == 5 && pData[0] == 0x30 && pData[1] == 0x00 && pData[2] == 0x00 && pData[3] == 0x00 && pData[4] == 0x00) {
        isPowerButton = true;
    }

    if (isPowerButton) {
        if (userPowerCallback) {
            userPowerCallback();
        } else {
            if (clientConnected && pInputMedia) {
                uint8_t report[2] = { 0x83, 0x00 };
                pInputMedia->setValue(report, 2);
                pInputMedia->notify();
                delay(20);
                report[0] = 0x00; report[1] = 0x00;
                pInputMedia->setValue(report, 2);
                pInputMedia->notify();
            }
        }
        return;
    }

    if (length == 2) {
        if (clientConnected && pInputMedia) {
            pInputMedia->setValue(pData, 2);
            pInputMedia->notify();
        }
    }
    else if (length == 8 && clientConnected && pInputKeyboard) {
        pInputKeyboard->setValue(pData, 8);
        pInputKeyboard->notify();
    }
    else if (length == 4 && clientConnected && pInputMouse) {
        pInputMouse->setValue(pData, 4);
        pInputMouse->notify();
    }
}

class Ur02ClientCallbacks : public NimBLEClientCallbacks {
    void onConnect(NimBLEClient* pClient) override {
        // Увеличиваем интервал соединения для снижения нагрузки на радио и уменьшения нагрева (80*1.25ms = 100ms)
        pClient->updateConnParams(80, 160, 0, 600);
    }
    void onDisconnect(NimBLEClient* pClient, int reason) override {
        lastFailTime = millis();
        startFastScan();
    }
};

class Ur02ScanCallbacks : public NimBLEScanCallbacks {
    void onResult(const NimBLEAdvertisedDevice* advertisedDevice) override {
        String devMac = advertisedDevice->getAddress().toString().c_str();

        if (doConnectUr02) return;

        if (devMac.equalsIgnoreCase(TARGET_REMOTE_MAC)) {
            if (millis() - lastFailTime < 5000) {
                return;
            }

            NimBLEDevice::getScan()->stop();
            delay(200);

            if (advDevice) {
                delete advDevice;
            }
            advDevice = new NimBLEAdvertisedDevice(*advertisedDevice);
            doConnectUr02 = true;
        }
    }
};

bool connectToUR02() {
    if (!advDevice) {
        lastFailTime = millis();
        return false;
    }

    if (!pUr02Client) {
        pUr02Client = NimBLEDevice::createClient();
        pUr02Client->setClientCallbacks(new Ur02ClientCallbacks());
    } else {
        if (pUr02Client->isConnected()) {
            pUr02Client->disconnect();
        }
    }

    pUr02Client->setConnectTimeout(5);

    if (!pUr02Client->connect(advDevice)) {
        lastFailTime = millis();
        return false;
    }

    if (!pUr02Client->secureConnection()) {
        if (NimBLEDevice::isBonded(advDevice->getAddress())) {
            NimBLEDevice::deleteBond(advDevice->getAddress());
        }
        pUr02Client->disconnect();
        lastFailTime = millis();
        return false;
    }

    NimBLERemoteService* pHid = pUr02Client->getService("1812");
    if (pHid) {
        auto chars = pHid->getCharacteristics(true);
        bool subscribedAny = false;
        for (auto* pChar : chars) {
            if (pChar->getUUID().equals(NimBLEUUID((uint16_t)0x2A4D)) && pChar->canNotify()) {
                pChar->subscribe(true, ur02NotifyCallback);
                subscribedAny = true;
            }
        }
        if (subscribedAny) {
            return true;
        }
    }

    pUr02Client->disconnect();
    lastFailTime = millis();
    return false;
}

void initBridge(const char* deviceName) {
    // Отключаем Wi-Fi для экономии энергии и снижения нагрева кристалла
    esp_wifi_stop();
    esp_wifi_deinit();

    NimBLEDevice::init(deviceName);
    NimBLEDevice::setPower(ESP_PWR_LVL_N3);
    NimBLEDevice::setSecurityAuth(true, false, true);
    NimBLEDevice::setSecurityIOCap(BLE_HS_IO_NO_INPUT_OUTPUT);

    NimBLEServer* pServer = NimBLEDevice::createServer();
    pServer->setCallbacks(new ServerCallbacks());

    pHidServer = new NimBLEHIDDevice(pServer);
    pInputKeyboard = pHidServer->getInputReport(1);
    pInputMedia    = pHidServer->getInputReport(2);
    pInputMouse    = pHidServer->getInputReport(3);

    pHidServer->setManufacturer("Espressif");
    pHidServer->setPnp(0x02, 0xe502, 0xa111, 0x0210);
    pHidServer->setHidInfo(0x00, 0x01);
    pHidServer->setReportMap((uint8_t*)hidReportMap, sizeof(hidReportMap));
    pHidServer->startServices();

    NimBLEAdvertising* pAdvertising = NimBLEDevice::getAdvertising();
    pAdvertising->addServiceUUID(pHidServer->getHidService()->getUUID());
    pAdvertising->start();

    NimBLEDevice::getScan()->setScanCallbacks(new Ur02ScanCallbacks());
    startFastScan();
}

void updateBridge() {
    if (doConnectUr02) {
        connectToUR02();
        doConnectUr02 = false;
        if (!pUr02Client || !pUr02Client->isConnected()) {
            startFastScan();
        }
    }

    if ((!pUr02Client || !pUr02Client->isConnected()) && !doConnectUr02) {
        NimBLEScan* pScan = NimBLEDevice::getScan();
        if (pScan->isScanning()) {
            if (millis() - scanTimer >= SCAN_DURATION_MS) {
                pScan->stop();
                isScanPaused = true;
                scanTimer = millis();
            }
        } else if (isScanPaused) {
            if (millis() - scanTimer >= SCAN_PAUSE_MS) {
                isScanPaused = false;
                pScan->start(0, false);
                scanTimer = millis();
            }
        } else {
            if (!pScan->isScanning()) {
                pScan->start(0, false);
                scanTimer = millis();
            }
        }
    }
}
