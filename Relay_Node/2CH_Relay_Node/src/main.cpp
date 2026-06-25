#include <Arduino.h>
#include <Arduino.h>
#include "painlessMesh.h"
#include <ArduinoJson.h>
#include <ESPAsyncWebServer.h>
#include <AsyncTCP.h>
#include "LittleFS.h"

// --- Config Hardware Pins ---
#define RELAY1_PIN   19   
#define RELAY2_PIN   5   
#define BUTTON1_PIN  25   
#define BUTTON2_PIN  26   
#define RESET_BUTTON 0     

// --- เพิ่มขา LED สำหรับสวิตช์ (Active Low) ---
#define LED1_PIN     27   
#define LED2_PIN     14   

// --- Objects ---
Scheduler userScheduler; 
painlessMesh  mesh;
AsyncWebServer server(80);

// --- Variables for Config ---
String nodeName; 
String meshPrefix, meshPassword;
uint16_t meshPort;
bool relayActiveLow = true; // เพิ่มเพื่อรับค่าจาก Config

const char* namePath = "/m_name.txt"; 
const char* prefixPath = "/m_prefix.txt";
const char* passPath = "/m_pass.txt";
const char* portPath = "/m_port.txt";
const char* activePath = "/m_active.txt"; // เพิ่ม Path เก็บค่า Active Low

// --- State Variables ---
unsigned long lastDebounceTime1 = 0;
unsigned long lastDebounceTime2 = 0;
const unsigned long debounceDelay = 50; 
int lastButtonState1 = HIGH;
int lastButtonState2 = HIGH;
int btnState1 = HIGH;
int btnState2 = HIGH;
size_t logServerId = 0;
unsigned long buttonPressStart = 0;
bool buttonActive = false;

// --- Function Prototypes ---
void receivedCallback( uint32_t from, String &msg );
void sendStatus(); 
void handleManualButtons();
void controlRelay(int relayId, bool turnOn);
void checkResetButton();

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

Task heartbeatTask(30000, TASK_FOREVER, []() {
    sendStatus();
});

void setup() {
    Serial.begin(115200);
    
    pinMode(RELAY1_PIN, OUTPUT);
    pinMode(RELAY2_PIN, OUTPUT);
    pinMode(LED1_PIN, OUTPUT);
    pinMode(LED2_PIN, OUTPUT);
    
    pinMode(BUTTON1_PIN, INPUT_PULLUP);
    pinMode(BUTTON2_PIN, INPUT_PULLUP);
    pinMode(RESET_BUTTON, INPUT_PULLUP);

    if(!LittleFS.begin(true)) return;

    nodeName = readFile(namePath);
    meshPrefix = readFile(prefixPath);
    meshPassword = readFile(passPath);
    String portStr = readFile(portPath);
    meshPort = (portStr != "") ? portStr.toInt() : 5555;
    
    // โหลดค่า Active Low จากไฟล์
    String activeStr = readFile(activePath);
    relayActiveLow = (activeStr == "0") ? false : true; 

    // ตั้งสถานะเริ่มต้น (คงคำสั่งเดิมไว้แต่เปลี่ยนตัวแปร)
    int OFF_STATE = relayActiveLow ? HIGH : LOW;
    digitalWrite(RELAY1_PIN, OFF_STATE);
    digitalWrite(RELAY2_PIN, OFF_STATE);
    digitalWrite(LED1_PIN, HIGH); 
    digitalWrite(LED2_PIN, HIGH);

    // 3. WiFi Manager Mode (คง Serial Debug เดิมไว้ครบถ้วน)
    if(meshPrefix == "" || meshPassword == "" || nodeName == "") {
        const char* apSSID = "RELAY-CONFIG-NODE";
        WiFi.softAP(apSSID);

        // --- ส่วนที่คงไว้ตามต้นฉบับ ---
        Serial.println("\n--- Entering Config Mode ---");
        Serial.print("SSID: "); Serial.println(apSSID);
        Serial.print("IP Address: "); Serial.println(WiFi.softAPIP());
        Serial.println("Please connect to the WiFi and open your browser.");
        Serial.println("----------------------------\n");
        // --------------------------

        server.on("/", HTTP_GET, [](AsyncWebServerRequest *request){
            request->send(LittleFS, "/wifimanager.html", "text/html");
        });

        server.on("/", HTTP_POST, [](AsyncWebServerRequest *request) {
            if(request->hasParam("m_name", true)) writeFile(namePath, request->getParam("m_name", true)->value().c_str());
            if(request->hasParam("m_prefix", true)) writeFile(prefixPath, request->getParam("m_prefix", true)->value().c_str());
            if(request->hasParam("m_pass", true)) writeFile(passPath, request->getParam("m_pass", true)->value().c_str());
            if(request->hasParam("m_port", true)) writeFile(portPath, request->getParam("m_port", true)->value().c_str());
            // เพิ่มการบันทึกค่า Active Low
            if(request->hasParam("m_active", true)) writeFile(activePath, request->getParam("m_active", true)->value().c_str());
            else writeFile(activePath, "0");
            
            request->send(200, "text/plain", "Relay Node Config Saved. Restarting...");
            delay(2000);
            ESP.restart();
        });

        server.serveStatic("/", LittleFS, "/");
        server.begin();
    } else {
        // 4. Mesh Mode (คง Serial Debug เดิมไว้ครบถ้วน)
        mesh.setDebugMsgTypes( ERROR | STARTUP | CONNECTION ); 
        mesh.init( meshPrefix, meshPassword, &userScheduler, meshPort );
        mesh.onReceive(&receivedCallback);
        userScheduler.addTask(heartbeatTask);
        heartbeatTask.enable();
        
        Serial.println("Relay Node [" + nodeName + "] Active!");
        Serial.print("Mesh Prefix: "); Serial.println(meshPrefix);
        Serial.print("Node ID: "); Serial.println(mesh.getNodeId());
    }
}

void loop() {
    checkResetButton(); 
    if (meshPrefix != "") {
        mesh.update();
        handleManualButtons(); 
    }
}

void checkResetButton() {
    if (digitalRead(RESET_BUTTON) == LOW) {
        if (!buttonActive) {
            buttonActive = true;
            buttonPressStart = millis();
        }
        if (millis() - buttonPressStart >= 3000) {
            Serial.println("Resetting configuration...");
            LittleFS.remove(namePath);
            LittleFS.remove(prefixPath);
            LittleFS.remove(passPath);
            LittleFS.remove(portPath);
            LittleFS.remove(activePath); // ลบไฟล์ Active Low ด้วย
            delay(500);
            ESP.restart();
        }
    } else {
        buttonActive = false;
    }
}

void controlRelay(int relayId, bool turnOn) {
    int pin = (relayId == 1) ? RELAY1_PIN : RELAY2_PIN;
    int ledPin = (relayId == 1) ? LED1_PIN : LED2_PIN;
    
    int pinState = relayActiveLow ? (turnOn ? LOW : HIGH) : (turnOn ? HIGH : LOW);
    digitalWrite(pin, pinState);
    digitalWrite(ledPin, turnOn ? LOW : HIGH); // LED ปุ่มกดส่วนใหญ่เป็น Active Low
    
    Serial.printf("Relay %d -> %s\n", relayId, turnOn ? "ON" : "OFF");
    sendStatus(); 
}

void sendStatus() {
    JsonDocument doc;
    doc["topic"] = "relay_status";
    doc["nodeId"] = mesh.getNodeId();
    doc["nodeName"] = nodeName; 
    
    bool r1_on = relayActiveLow ? (digitalRead(RELAY1_PIN) == LOW) : (digitalRead(RELAY1_PIN) == HIGH);
    bool r2_on = relayActiveLow ? (digitalRead(RELAY2_PIN) == LOW) : (digitalRead(RELAY2_PIN) == HIGH);

    doc["R1"] = r1_on ? "ON" : "OFF";
    doc["R2"] = r2_on ? "ON" : "OFF";

    String str;
    serializeJson(doc, str);
    if (logServerId != 0) mesh.sendSingle(logServerId, str);
    else mesh.sendBroadcast(str);
}

void handleManualButtons() {
    int reading1 = digitalRead(BUTTON1_PIN);
    if (reading1 != lastButtonState1) lastDebounceTime1 = millis();
    if ((millis() - lastDebounceTime1) > debounceDelay) {
        if (reading1 != btnState1) {
            btnState1 = reading1;
            if (btnState1 == LOW) {
                bool currentR1 = relayActiveLow ? (digitalRead(RELAY1_PIN) == LOW) : (digitalRead(RELAY1_PIN) == HIGH);
                controlRelay(1, !currentR1);
            }
        }
    }
    lastButtonState1 = reading1;

    int reading2 = digitalRead(BUTTON2_PIN);
    if (reading2 != lastButtonState2) lastDebounceTime2 = millis();
    if ((millis() - lastDebounceTime2) > debounceDelay) {
        if (reading2 != btnState2) {
            btnState2 = reading2;
            if (btnState2 == LOW) {
                bool currentR2 = relayActiveLow ? (digitalRead(RELAY2_PIN) == LOW) : (digitalRead(RELAY2_PIN) == HIGH);
                controlRelay(2, !currentR2);
            }
        }
    }
    lastButtonState2 = reading2;
}

void receivedCallback( uint32_t from, String &msg ) {
    JsonDocument doc;
    if (deserializeJson(doc, msg)) return;
    String topic = doc["topic"].as<String>();
    if (topic == "logServer" || topic == "BRIDGE") {
        logServerId = doc["nodeId"];
    } else if (topic == "exeNode") {
        size_t targetId = doc["nodeId"];
        if (targetId == 0 || targetId == mesh.getNodeId()) {
            String cmd = doc["exeCmd"].as<String>();
            cmd.trim();
            cmd.toLowerCase();
            if      (cmd == "r1on")  controlRelay(1, true);
            else if (cmd == "r1off") controlRelay(1, false);
            else if (cmd == "r2on")  controlRelay(2, true);
            else if (cmd == "r2off") controlRelay(2, false);
        }
    }
}