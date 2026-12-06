#include <NimBLEDevice.h>

static NimBLEAdvertisedDevice* advDevice = nullptr;
static NimBLEClient* pClient = nullptr;
static bool doConnect = false;

// Эту функцию вы опишете в основном скетче
void onButtonPress(uint16_t code);

// Обработка входящих данных от пульта
void notifyCallback(NimBLERemoteCharacteristic* pChar, uint8_t* pData, size_t length, bool isNotify) {
    uint16_t code = 0;

    // У HID-пультов обычные кнопки (стрелки, OK) часто идут 3-м байтом в 8-байтном пакете,
    // а мультимедийные (громкость, назад, домой) — первыми 2 байтами.
    if (length == 8) {
        code = *pData; // Клавиатурный скан-код (например, 0x28 для OK, 0x52 для Вверх)
    } else if (length >= 2) {
        code = *pData | (*pData << 8); // Мультимедиа-код (например, 0x00E9 для Громкость +)
    } else if (length == 1) {
        code = *pData;
    }

    // Игнорируем пакет отпускания кнопки (нули)
    if (code != 0) {
        onButtonPress(code);
    }
}

// Коллбэк разрыва связи для автоматического переподключения
class ClientCallbacks : public NimBLEClientCallbacks {
    void onDisconnect(NimBLEClient* pClient, int reason) override {
        Serial.println("Пульт уснул или отключился. Жду пробуждения...");
        NimBLEDevice::getScan()->start(0, false);
    }
};

// Коллбэк сканера для поиска пульта UR02
class ScanCallbacks : public NimBLEScanCallbacks {
    void onResult(const NimBLEAdvertisedDevice* advertisedDevice) override {
        if (advertisedDevice->haveName() && advertisedDevice->getName() == "UR02") {
            Serial.print("Найден UR02! Адрес: ");
            Serial.println(advertisedDevice->getAddress().toString().c_str());
            
            NimBLEDevice::getScan()->stop();
            if (advDevice) delete advDevice;
            advDevice = new NimBLEAdvertisedDevice(*advertisedDevice);
            doConnect = true;
        }
    }
};

bool connectToUR02() {
    if (!pClient) {
        pClient = NimBLEDevice::createClient();
        pClient->setClientCallbacks(new ClientCallbacks());
    }

    if (!pClient->connect(advDevice)) {
        return false;
    }

    // Обязательное сопряжение (Bonding), иначе пульт не отдаст нажатия
    pClient->secureConnection();

    NimBLERemoteService* pHidService = pClient->getService("1812");
    if (pHidService) {
        const auto& chars = pHidService->getCharacteristics(true);
        for (auto* pChar : chars) {
            if (pChar->getUUID().equals(NimBLEUUID((uint16_t)0x2A4D)) && pChar->canNotify()) {
                pChar->subscribe(true, notifyCallback);
            }
        }
        Serial.println("Пульт UR02 подключен и готов!");
        return true;
    }
    
    pClient->disconnect();
    return false;
}

void initUR02() {
    NimBLEDevice::init("ESP32-S3-Host");
    NimBLEDevice::setSecurityAuth(true, false, true);
    NimBLEDevice::setSecurityIOCap(BLE_HS_IO_NO_INPUT_OUTPUT);

    NimBLEScan* pScan = NimBLEDevice::getScan();
    pScan->setScanCallbacks(new ScanCallbacks());
    pScan->setActiveScan(true);
    pScan->start(0, false);
}

void updateUR02() {
    if (doConnect) {
        doConnect = false;
        if (!connectToUR02()) {
            delay(1000);
            NimBLEDevice::getScan()->start(0, false);
        }
    }
}