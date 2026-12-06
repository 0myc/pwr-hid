#include "BLE_Bridge.h"
#include "esp32-hal-cpu.h" // Подключаем заголовочный файл для работы с частотой CPU

void setup() {
  // Принудительно устанавливаем частоту процессора 80 МГц для снижения энергопотребления и нагрева
  setCpuFrequencyMhz(80);

  Serial.begin(115200);
  delay(1500);
  
  // Устанавливаем callback для кнопки питания
  setPowerButtonCallback([]() {
    Serial.println("[Кнопка] Нажата кнопка Power на пульте!");
  });

  // Запускаем мост. В Bluetooth на ПК/ТВ он будет виден как "ESP32-UR02-Bridge"
  initBridge("ESP32-UR02-Bridge");
  Serial.println("Мост запущен! Подключите ПК/ТВ к ESP32 и переведите пульт UR02 в режим сопряжения.");
}

void loop() {
  updateBridge();
}
