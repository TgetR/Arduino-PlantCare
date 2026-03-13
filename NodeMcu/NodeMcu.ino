#include <ESP8266WiFi.h>
#include <ESP8266HTTPClient.h>
#include <WiFiClient.h>
#include <ArduinoJson.h>
#include <DHT.h>
#include <time.h>

// --- Настройки Wi-Fi ---
const char* ssid = "Esp8266";
const char* password = "esp8266pass";

// --- Настройки сервера ---
// Пока домен и SSL-сертификаты окончательно не обновятся по всему миру, 
// надежнее всего отправлять данные напрямую по IP-адресу через HTTP
const char* serverName = "https://iot.selot.ru/api/data"; // Теперь по домену и с https
const String apiKey = "secret_key";
const int deviceId = 1;

// --- Настройки датчика DHT ---
// У NodeMCU пин D2 соответствует GPIO 4
#define DHTPIN 4      
#define DHTTYPE DHT11
// --- Настройки датчика света ---
#define LIGHT_AO_PIN A0  // Аналоговый пин
#define LIGHT_DO_PIN 5   // Цифровой пин D1 (GPIO 5)
// --- Настройки реле ---
#define RELAY_PIN 14 // Пин D5 (GPIO 14)

DHT dht(DHTPIN, DHTTYPE);

void setup() {
  Serial.begin(115200);
  dht.begin();

  // Подключение к Wi-Fi
  WiFi.begin(ssid, password);
  Serial.print("Connecting to WiFi");
  while(WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }
  
  Serial.println("\nConnected to WiFi network with IP Address: ");
  Serial.println(WiFi.localIP());

  configTime(3 * 3600, 0, "pool.ntp.org", "time.nist.gov");
  
  Serial.print("Ожидание синхронизации времени");
  while (time(nullptr) < 1000000000ul) {
    Serial.print(".");
    delay(500);
  }
  Serial.println("\nВремя успешно синхронизировано!");

  pinMode(LIGHT_DO_PIN, INPUT);

  pinMode(RELAY_PIN, OUTPUT_OPEN_DRAIN); // Магический режим для 5V реле
  digitalWrite(RELAY_PIN, HIGH); // HIGH для Low-Level реле означает ВЫКЛ
}

void loop() {
  // Проверяем, есть ли подключение к интернету
  if(WiFi.status() == WL_CONNECTED){
    WiFiClientSecure client;
    // Указываем не проверять подлинность корневого сертификата 
    // (экономит память контроллера, но сохраняет надежное шифрование канала)
    client.setInsecure(); 
    client.setBufferSizes(1024, 1024);
    
    HTTPClient http;
    http.setTimeout(15000);

    // Инициализация HTTPS соединения
    http.begin(client, serverName);
    http.addHeader("Content-Type", "application/json");

    // Чтение данных с датчика
    float t = dht.readTemperature();
    float h = dht.readHumidity();

    // Проверка на ошибки чтения (если провода отошли)
    if (isnan(t) || isnan(h)) {
      Serial.println("Failed to read from DHT sensor!");
      delay(2000);
      return;
    }

    // Чтение датчика света
    int lightAnalogValue = analogRead(LIGHT_AO_PIN); // От 0 до 1023
    int lightDigitalValue = digitalRead(LIGHT_DO_PIN); // 0 или 1
    
    // --- ЛОГИКА РЕЛЕ И ВРЕМЕНИ ---
    
    // Получаем текущее время
    time_t now = time(nullptr);
    struct tm* timeinfo = localtime(&now);
    int currentHour = timeinfo->tm_hour; // Текущий час (0-23)

    // Задаем расписание: с 7 утра до 22:00
    bool isDaytime = (currentHour >= 7 && currentHour < 22);

    int relayState = 0;

    // Реле включается ТОЛЬКО если сейчас день И датчик говорит, что темно
    if (isDaytime && lightDigitalValue == 1) {
      digitalWrite(RELAY_PIN, LOW); // Включаем реле (Low-Level Trigger)
      relayState = 1;
      Serial.println("Лента ВКЛЮЧЕНА (День + Темно)");
    } else {
      digitalWrite(RELAY_PIN, HIGH); // Выключаем реле
      relayState = 0;
      
      if (!isDaytime) {
        Serial.println("Лента ВЫКЛЮЧЕНА (Ночной режим)");
      } else {
        Serial.println("Лента ВЫКЛЮЧЕНА (Достаточно естественного света)");
      }
    }
// --- Формирование JSON ---
    StaticJsonDocument<768> doc; // Немного увеличим память под JSON (было 512)
    doc["device_id"] = deviceId;
    doc["api_key"] = apiKey;

    // Создаем массив readings
    JsonArray readings = doc.createNestedArray("readings");

    // Добавляем объект температуры
    JsonObject tempObj = readings.createNestedObject();
    tempObj["sensor_type"] = "temperature";
    tempObj["value"] = t;
    tempObj["unit"] = "°C";

    // Добавляем объект влажности
    JsonObject humObj = readings.createNestedObject();
    humObj["sensor_type"] = "humidity";
    humObj["value"] = h;
    humObj["unit"] = "%";

    // Добавляем объект освещенности (Аналоговый)
    JsonObject lightAnalogObj = readings.createNestedObject();
    lightAnalogObj["sensor_type"] = "light_analog";
    lightAnalogObj["value"] = lightAnalogValue;
    lightAnalogObj["unit"] = "raw";

    // Добавляем объект освещенности (Цифровой - срабатывание порога)
    JsonObject lightDigitalObj = readings.createNestedObject();
    lightDigitalObj["sensor_type"] = "light_digital";
    lightDigitalObj["value"] = lightDigitalValue;
    lightDigitalObj["unit"] = "state";
    // Добавляем статус реле
    JsonObject relayObj = readings.createNestedObject();
    relayObj["sensor_type"] = "relay_status";
    relayObj["value"] = relayState;
    relayObj["unit"] = "state";
    // --------------------------

    // Сериализуем JSON в строку
    String requestBody;
    serializeJson(doc, requestBody);

    Serial.println("Sending data: " + requestBody);

    // --- Отправка POST запроса ---
    int httpResponseCode = http.POST(requestBody);

    // Проверка ответа от сервера
    if (httpResponseCode > 0) {
      Serial.print("HTTP Response code: ");
      Serial.println(httpResponseCode);
      String payload = http.getString();
      Serial.println("Server response: " + payload);
    }
    else {
      Serial.print("Error code: ");
      Serial.println(httpResponseCode);
    }
    
    http.end(); // Закрываем соединение
  } else {
    Serial.println("WiFi Disconnected");
  }

  // Ждем 60 секунд (60000 миллисекунд) перед следующей отправкой
  delay(5000);
}