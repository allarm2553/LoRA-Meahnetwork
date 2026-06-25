#include <Arduino.h>
#include "painlessMesh.h"
#include <RadioLib.h>
#include "SSD1306Wire.h"
#include <ArduinoJson.h>
#include <SPI.h>
#include <queue>
#include <ESPAsyncWebServer.h>
#include <AsyncTCP.h>
#include "LittleFS.h"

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
#define RESET_BUTTON 0  // Flash Button (GPIO 0)
#define LORA_FREQ    433.0 

// --- Objects ---
SSD1306Wire display(0x3c, OLED_SDA, OLED_SCL);
SX1262 radio = new Module(LORA_NSS, LORA_DIO1, LORA_RST, LORA_BUSY);
painlessMesh mesh;
Scheduler userScheduler;
AsyncWebServer server(80);

// --- Variables for Config & Storage ---
String meshPrefix, meshPassword;
uint16_t meshPort;
const char* prefixPath = "/m_prefix.txt";
const char* passPath = "/m_pass.txt";
const char* portPath = "/m_port.txt";

// --- Queue & LoRa Flags ---
std::queue<String> txQueue;
volatile bool receivedFlag = false;
unsigned long lastTxTime = 0;
const int MIN_TX_INTERVAL = 200;

// --- Reset Button Timer ---
unsigned long buttonPressStart = 0;
bool buttonActive = false;

// --- Forward Declarations ---
void setFlag(void) { receivedFlag = true; }
void receivedCallback( uint32_t from, String &msg );
void processQueue();

// --- LittleFS Helpers ---
String readFile(const char * path) {
    File file = LittleFS.open(path, "r");
    if(!file) return String();
    String content = file.readStringUntil('\n');
    content.trim();
    file.close();
    return content;
}

void writeFile(const char * path, const char * message) {
    File file = LittleFS.open(path, "w");
    if(file) file.print(message);
    file.close();
}

// --- Task: Heartbeat ---
Task logServerTask(10000, TASK_FOREVER, []() {
    JsonDocument doc;
    doc["nodeId"] = mesh.getNodeId();
    doc["role"] = "BRIDGE";
    doc["qSize"] = txQueue.size();
    String str;
    serializeJson(doc, str);
    mesh.sendBroadcast(str);
});

void setup() {
    Serial.begin(115200);
    delay(1000);

    // 1. Hardware Init (OLED & Vext)
    pinMode(VEXT_CTRL, OUTPUT); digitalWrite(VEXT_CTRL, LOW); delay(100);
    pinMode(OLED_RST, OUTPUT); digitalWrite(OLED_RST, LOW); delay(20); digitalWrite(OLED_RST, HIGH); delay(50);
    pinMode(RESET_BUTTON, INPUT_PULLUP);

    display.init();
    display.flipScreenVertically();
    display.setFont(ArialMT_Plain_10);

    if(!LittleFS.begin(true)) {
        Serial.println("LittleFS Mount Failed");
        return;
    }

    // 2. Load Config from Filesystem
    meshPrefix = readFile(prefixPath);
    meshPassword = readFile(passPath);
    String portStr = readFile(portPath);
    meshPort = (portStr != "") ? portStr.toInt() : 5555;

    // 3. Check if Config exists, if not start WiFi Manager (AP Mode)
    if(meshPrefix == "" || meshPassword == "") {
        Serial.println("\n--- CONFIGURATION MODE ---");
        Serial.println("SSID: MESH-SERVER-CONFIG-V3");
        Serial.println("PASS: (None)");
        Serial.println("IP  : 192.168.4.1");
        Serial.println("--------------------------");

        display.clear();
        display.drawString(0,0, "Mode: WiFi Manager");
        display.drawString(0,12, "WiFi: MESH-SERVER-CONFIG-V3");
        display.drawString(0,24, "IP: 192.168.4.1");
        display.display();

        WiFi.softAP("MESH-SERVER-CONFIG-V3");
        
        server.on("/", HTTP_GET, [](AsyncWebServerRequest *request){
            Serial.println("[Web]: Config Page Accessed.");
            request->send(LittleFS, "/wifimanager.html", "text/html");
        });

        server.on("/", HTTP_POST, [](AsyncWebServerRequest *request) {
            Serial.println("[Web]: Receiving New Settings...");
            if(request->hasParam("m_prefix", true)) {
                String val = request->getParam("m_prefix", true)->value();
                writeFile(prefixPath, val.c_str());
                Serial.println("Saved Prefix: " + val);
            }
            if(request->hasParam("m_pass", true)) {
                String val = request->getParam("m_pass", true)->value();
                writeFile(passPath, val.c_str());
                Serial.println("Saved Password: ****");
            }
            if(request->hasParam("m_port", true)) {
                String val = request->getParam("m_port", true)->value();
                writeFile(portPath, val.c_str());
                Serial.println("Saved Port: " + val);
            }
            
            request->send(200, "text/plain", "Saved! Device will restart and join Mesh.");
            delay(2000);
            ESP.restart();
        });
        
        server.serveStatic("/", LittleFS, "/");
        server.begin();
    } else {
        // 4. Start Mesh & LoRa
        Serial.println("\n[System]: Config loaded. Starting Mesh...");
        Serial.printf("Prefix: %s, Port: %d\n", meshPrefix.c_str(), meshPort);
        
        SPI.begin(LORA_SCK, LORA_MISO, LORA_MOSI, LORA_NSS);
        int state = radio.begin(LORA_FREQ);
        if (state == RADIOLIB_ERR_NONE) {
            radio.setBandwidth(250.0);
            radio.setSpreadingFactor(7);
            radio.setCodingRate(5);
            radio.setPreambleLength(8);
            radio.setSyncWord(0x12);
            radio.setDio1Action(setFlag);
            radio.startReceive();
            Serial.println(F("LoRa: Balanced Mode Configured."));
        } else {
            Serial.printf("LoRa Error: %d\n", state);
        }

        mesh.setDebugMsgTypes( ERROR | STARTUP ); 
        mesh.init( meshPrefix, meshPassword, &userScheduler, meshPort );
        mesh.onReceive(&receivedCallback);
        userScheduler.addTask(logServerTask); 
        logServerTask.enable();

        display.clear();
        display.drawString(0,0, "Mesh Active: " + meshPrefix);
        display.display();
    }
}

void loop() {
    // --- PART 1: Reset Button Logic (GPIO 0) ---
    if (digitalRead(RESET_BUTTON) == LOW) {
        if (!buttonActive) {
            buttonActive = true;
            buttonPressStart = millis();
            Serial.println("\n[Reset]: Button Held. Resetting in 3s...");
        }
        unsigned long duration = millis() - buttonPressStart;
        
        display.clear();
        display.drawString(0, 0, "Hold 3s to Reset");
        display.drawProgressBar(0, 20, 120, 10, (duration / 3000.0) * 100);
        display.display();

        if (duration >= 3000) {
            Serial.println("[Reset]: Wiping configuration and restarting...");
            LittleFS.remove(prefixPath);
            LittleFS.remove(passPath);
            LittleFS.remove(portPath);
            display.clear();
            display.drawString(0, 20, "Resetting...");
            display.display();
            delay(1000);
            ESP.restart();
        }
    } else {
        if (buttonActive) { 
            buttonActive = false; 
            Serial.println("[Reset]: Cancelled.");
        }
    }

    // --- PART 2: Core Mesh & LoRa Logic ---
    if (meshPrefix != "") {
        mesh.update();

        // LoRa Receive -> Mesh Broadcast
        if(receivedFlag) {
            receivedFlag = false;
            String recvData;
            if (radio.readData(recvData) == RADIOLIB_ERR_NONE) {
                mesh.sendBroadcast(recvData);
                Serial.println("[LoRa -> Mesh]: " + recvData);
            }
            radio.startReceive();
        }

        // Mesh Queue -> LoRa Transmit
        processQueue();
    }
}

void receivedCallback( uint32_t from, String &msg ) {
    if (msg.indexOf("BRIDGE") != -1) return;
    int lastBrace = msg.lastIndexOf('}');
    if (lastBrace != -1) {
        String cleanMsg = msg.substring(0, lastBrace + 1);
        txQueue.push(cleanMsg);
        Serial.println("[Mesh -> Queue]: " + cleanMsg);
    }
}

void processQueue() {
    if (!txQueue.empty() && (millis() - lastTxTime > MIN_TX_INTERVAL)) {
        String msgToSend = txQueue.front();
        int state = radio.transmit(msgToSend);
        if (state == RADIOLIB_ERR_NONE) {
            txQueue.pop();
            lastTxTime = millis();
            Serial.println("[LoRa TX]: Success");
        } else {
            Serial.printf("[LoRa TX Error]: %d\n", state);
        }
        radio.startReceive();
    }
}