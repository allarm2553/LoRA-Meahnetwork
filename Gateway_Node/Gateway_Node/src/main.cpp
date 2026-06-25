#include <SPI.h>
#include <RadioLib.h> 
#include "SSD1306Wire.h" 
#include <WiFi.h>
#include <PubSubClient.h> 
#include <ArduinoJson.h> 
#include <ESPAsyncWebServer.h>
#include <AsyncTCP.h>
#include "LittleFS.h"

// --- Config MQTT Server Default ---
const int mqtt_port_default = 1883;

// --- Pin Config Heltec V3.2 ---
#define LORA_NSS     8
#define LORA_SCK     9
#define LORA_MOSI    10
#define LORA_MISO    11
#define LORA_RST     12
#define LORA_BUSY    13
#define LORA_DIO1    14
#define VEXT_CTRL    36 
#define OLED_RST     21
#define OLED_SDA     17
#define OLED_SCL     18
#define BUTTON_PIN   0 
#define LORA_FREQ    433.0 

// --- Objects ---
SSD1306Wire display(0x3c, OLED_SDA, OLED_SCL);
SX1262 radio = new Module(LORA_NSS, LORA_DIO1, LORA_RST, LORA_BUSY);
WiFiClient espClient;
PubSubClient client(espClient);
AsyncWebServer server(80);
AsyncWebSocket ws("/ws"); 

// --- Config Variables ---
String q_ssid, q_pass, m_prefix, m_pass, mqtt_server, mqtt_user, mqtt_pass;
int m_port;
const char* configPath = "/config.json";

// --- Global Variables ---
String chipId;          
String pubTopic;        
String subTopic;        
volatile bool receivedFlag = false; 
unsigned long lastReconnectAttempt = 0; 
unsigned long pressStart = 0;          

// --- Functions ---
String getChipID() {
  uint64_t mac = ESP.getEfuseMac();
  char buf[13];
  sprintf(buf, "%04X%08X", (uint16_t)(mac >> 32), (uint32_t)mac);
  return String(buf);
}

void setFlag(void) { receivedFlag = true; }

void sendToDashboard(String type, String data, float rssi = 0) {
  JsonDocument doc;
  doc["type"] = type;
  doc["data"] = data;
  doc["rssi"] = rssi;
  doc["mqtt"] = client.connected() ? "Connected" : "Disconnected";
  doc["chipId"] = chipId;
  doc["pub"] = pubTopic;
  doc["sub"] = subTopic;
  String out;
  serializeJson(doc, out);
  ws.textAll(out);
}

void loadConfig() {
  if (LittleFS.exists(configPath)) {
    File file = LittleFS.open(configPath, "r");
    JsonDocument doc;
    deserializeJson(doc, file);
    q_ssid = doc["q_ssid"] | "";
    q_pass = doc["q_pass"] | "";
    m_prefix = doc["m_prefix"] | "";
    m_pass = doc["m_pass"] | "";
    m_port = doc["m_port"] | 5555;
    mqtt_server = doc["mqtt_server"] | "broker.emqx.io";
    mqtt_user = doc["mqtt_user"] | "";
    mqtt_pass = doc["mqtt_pass"] | "";
    file.close();
  }
}

void saveConfig() {
  JsonDocument doc;
  doc["q_ssid"] = q_ssid; doc["q_pass"] = q_pass;
  doc["m_prefix"] = m_prefix; doc["m_pass"] = m_pass;
  doc["m_port"] = m_port;
  doc["mqtt_server"] = mqtt_server; doc["mqtt_user"] = mqtt_user; doc["mqtt_pass"] = mqtt_pass;
  File file = LittleFS.open(configPath, "w");
  serializeJson(doc, file);
  file.close();
}

void callback(char* topic, byte* payload, unsigned int length) {
  String message;
  for (int i = 0; i < length; i++) message += (char)payload[i];
  Serial.print("MQTT RX: "); Serial.println(message);
  sendToDashboard("mqtt_rx", message);
  JsonDocument doc;
  DeserializationError error = deserializeJson(doc, message);
  if (!error) {
    if (doc["topic"].isNull()) doc["topic"] = "exeNode"; 
    String loraMsg;
    serializeJson(doc, loraMsg);
    Serial.print("LoRa TX: "); Serial.println(loraMsg);
    int state = radio.transmit(loraMsg);
    if (state == RADIOLIB_ERR_NONE) {
        Serial.println("TX Success");
        sendToDashboard("lora_tx", loraMsg);
    }
    radio.startReceive();
  }
}

void reconnect() {
  if (millis() - lastReconnectAttempt > 5000) {
    lastReconnectAttempt = millis();
    Serial.print("Attempting MQTT connection... ");
    String clientId = "HeltecV3-" + chipId;
    if (client.connect(clientId.c_str(), mqtt_user.c_str(), mqtt_pass.c_str())) {
      Serial.println("connected");
      client.subscribe(subTopic.c_str());
      String onlineMsg = "{\"status\":\"online\", \"gateway\":\"" + chipId + "\"}";
      client.publish(pubTopic.c_str(), onlineMsg.c_str());
      
      display.clear();
      display.drawString(0, 0, "MQTT Connected");
      display.drawString(0, 12, "IP: " + WiFi.localIP().toString());
      display.drawString(0, 24, "ID: " + chipId);
      display.drawString(0, 36, "Waiting LoRa...");
      display.display();
      lastReconnectAttempt = 0;
    } else {
      Serial.print("failed, rc="); Serial.println(client.state());
    }
  }
}

void setup() {
  Serial.begin(115200);
  chipId = getChipID();

  pinMode(VEXT_CTRL, OUTPUT); digitalWrite(VEXT_CTRL, LOW); delay(100);
  pinMode(BUTTON_PIN, INPUT_PULLUP); 
  pinMode(OLED_RST, OUTPUT);
  digitalWrite(OLED_RST, LOW); delay(20); digitalWrite(OLED_RST, HIGH);
  
  display.init(); display.flipScreenVertically(); display.setFont(ArialMT_Plain_10);

  if(!LittleFS.begin(true)) { Serial.println("FS Error"); return; }
  loadConfig();

  if (q_ssid == "") {
    WiFi.softAP("Heltec-Gateway-AP");
    Serial.println("\n--- CONFIGURATION MODE ---");
    Serial.println("SSID: Heltec-Gateway-AP");
    Serial.println("IP  : 192.168.4.1");
    Serial.println("--------------------------");

    server.on("/", HTTP_GET, [](AsyncWebServerRequest *r){ r->send(LittleFS, "/config.html", "text/html"); });
    server.on("/style.css", HTTP_GET, [](AsyncWebServerRequest *r){ r->send(LittleFS, "/style.css", "text/css"); });
    server.on("/save", HTTP_POST, [](AsyncWebServerRequest *r){
      q_ssid = r->getParam("q_ssid", true)->value();
      q_pass = r->getParam("q_pass", true)->value();
      m_prefix = r->getParam("m_prefix", true)->value();
      m_pass = r->getParam("m_pass", true)->value();
      m_port = r->getParam("m_port", true)->value().toInt();
      mqtt_server = r->getParam("mqtt_server", true)->value();
      mqtt_user = r->getParam("mqtt_user", true)->value();
      mqtt_pass = r->getParam("mqtt_pass", true)->value();
      saveConfig();
      r->send(200, "text/plain", "Saved! Device will restart.");
      delay(2000); ESP.restart();
    });
    server.begin();
    display.clear();
    display.drawString(0, 0, "WiFi Config Mode");
    display.drawString(0, 15, "AP: Heltec-Gateway-AP");
    display.drawString(0, 30, "IP: 192.168.4.1"); display.display();
  } else {
    display.clear(); display.drawString(0, 0, "Connecting WiFi..."); display.display();
    WiFi.begin(q_ssid.c_str(), q_pass.c_str());
    pubTopic = "gateway/" + chipId + "/rx";
    subTopic = "gateway/" + chipId + "/command";

    SPI.begin(LORA_SCK, LORA_MISO, LORA_MOSI, LORA_NSS);
    if (radio.begin(LORA_FREQ) == RADIOLIB_ERR_NONE) {
      radio.setBandwidth(250.0); 
      radio.setSpreadingFactor(7); 
      radio.setDio1Action(setFlag);
      radio.startReceive();
    }
    client.setServer(mqtt_server.c_str(), mqtt_port_default);
    client.setCallback(callback);
    client.setSocketTimeout(15); 
    client.setKeepAlive(60);

    server.addHandler(&ws);
    server.on("/", HTTP_GET, [](AsyncWebServerRequest *r){ r->send(LittleFS, "/index.html", "text/html"); });
    server.serveStatic("/", LittleFS, "/");
    server.begin();
  }
}

void loop() {
  if (digitalRead(BUTTON_PIN) == LOW) {
    if (pressStart == 0) pressStart = millis();
    if (millis() - pressStart > 3000) {
      LittleFS.remove(configPath);
      ESP.restart();
    }
  } else { pressStart = 0; }

  if (q_ssid != "") {
    if (WiFi.status() == WL_CONNECTED) {
      if (!client.connected()) reconnect();
      client.loop();
    }
    ws.cleanupClients();
    if(receivedFlag) {
      receivedFlag = false;
      String recvData;
      if (radio.readData(recvData) == RADIOLIB_ERR_NONE) {
        float currentRssi = radio.getRSSI();
        Serial.println("LoRa RX: " + recvData);
        sendToDashboard("lora_rx", recvData, currentRssi);

        JsonDocument doc; JsonDocument nodeDoc;
        if (!deserializeJson(nodeDoc, recvData)) doc["node_payload"] = nodeDoc;
        else doc["raw_msg"] = recvData;

        doc["gateway_id"] = chipId;
        doc["rssi"] = currentRssi;
        String mqttMsg; serializeJson(doc, mqttMsg);
        if(client.connected()) client.publish(pubTopic.c_str(), mqttMsg.c_str());

        display.clear();
        display.drawString(0, 0, "IP: " + WiFi.localIP().toString());
        display.drawString(0, 12, "ID: " + chipId);
        display.drawString(0, 24, "RX LoRa -> MQTT");
        display.drawStringMaxWidth(0, 36, 128, recvData);
        display.display();
      } 
      radio.startReceive();
    }
  }
}