#include <Arduino.h>
#include "painlessMesh.h"
#include <ArduinoJson.h>
#include <ESPAsyncWebServer.h>
#include <AsyncTCP.h>
#include "LittleFS.h"

// --- Config Hardware Pins (เหลือเฉพาะ Relay) ---
#define RELAY1_PIN   32   
#define RELAY2_PIN   33   
#define RELAY3_PIN   25   
#define RELAY4_PIN   26   

#define RESET_BUTTON 0     

// --- Objects ---
Scheduler userScheduler; 
painlessMesh  mesh;
AsyncWebServer server(80);

// --- Variables for Config ---
String nodeName; 
String meshPrefix, meshPassword;
uint16_t meshPort;
bool relayActiveLow = true; 

const char* namePath = "/m_name.txt"; 
const char* prefixPath = "/m_prefix.txt";
const char* passPath = "/m_pass.txt";
const char* portPath = "/m_port.txt";
const char* activePath = "/m_active.txt"; 

size_t logServerId = 0;
unsigned long buttonPressStart = 0;
bool buttonActive = false;

// --- Function Prototypes ---
void receivedCallback( uint32_t from, String &msg );
void sendStatus(); 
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

// ส่งสถานะกลับไปยัง Mesh ทุก 30 วินาที
Task heartbeatTask(30000, TASK_FOREVER, []() {
    sendStatus();
});

void setup() {
    Serial.begin(115200);
    
    // ตั้งค่า Pin Relay
    pinMode(RELAY1_PIN, OUTPUT); pinMode(RELAY2_PIN, OUTPUT);
    pinMode(RELAY3_PIN, OUTPUT); pinMode(RELAY4_PIN, OUTPUT);
    pinMode(RESET_BUTTON, INPUT_PULLUP);

    if(!LittleFS.begin(true)) {
        Serial.println("LittleFS Mount Failed");
        return;
    }

    // โหลดค่า Config
    nodeName = readFile(namePath);
    meshPrefix = readFile(prefixPath);
    meshPassword = readFile(passPath);
    String portStr = readFile(portPath);
    meshPort = (portStr != "") ? portStr.toInt() : 5555;
    
    String activeStr = readFile(activePath);
    relayActiveLow = (activeStr == "0") ? false : true; 

    // ตั้งค่าสถานะเริ่มต้นของ Relay (OFF ตามค่า Config)
    int OFF_STATE = relayActiveLow ? HIGH : LOW;
    digitalWrite(RELAY1_PIN, OFF_STATE); digitalWrite(RELAY2_PIN, OFF_STATE);
    digitalWrite(RELAY3_PIN, OFF_STATE); digitalWrite(RELAY4_PIN, OFF_STATE);

    if(meshPrefix == "" || meshPassword == "" || nodeName == "") {
        WiFi.softAP("RELAY-CONFIG-NODE");
        Serial.println("\n--- Entering Config Mode ---");
        Serial.print("IP Address: "); Serial.println(WiFi.softAPIP());

        server.on("/", HTTP_GET, [](AsyncWebServerRequest *request){
            request->send(LittleFS, "/wifimanager.html", "text/html");
        });

        server.on("/", HTTP_POST, [](AsyncWebServerRequest *request) {
            if(request->hasParam("m_name", true)) writeFile(namePath, request->getParam("m_name", true)->value().c_str());
            if(request->hasParam("m_prefix", true)) writeFile(prefixPath, request->getParam("m_prefix", true)->value().c_str());
            if(request->hasParam("m_pass", true)) writeFile(passPath, request->getParam("m_pass", true)->value().c_str());
            if(request->hasParam("m_port", true)) writeFile(portPath, request->getParam("m_port", true)->value().c_str());
            if(request->hasParam("m_active", true)) writeFile(activePath, request->getParam("m_active", true)->value().c_str());
            else writeFile(activePath, "0");
            
            request->send(200, "text/plain", "Config Saved. Restarting...");
            delay(2000);
            ESP.restart();
        });

        server.serveStatic("/", LittleFS, "/");
        server.begin();
    } else {
        mesh.setDebugMsgTypes( ERROR | STARTUP | CONNECTION ); 
        mesh.init( meshPrefix, meshPassword, &userScheduler, meshPort );
        mesh.onReceive(&receivedCallback);
        userScheduler.addTask(heartbeatTask);
        heartbeatTask.enable();
        
        Serial.println("Relay Node [" + nodeName + "] Active!");
        Serial.print("Node ID: "); Serial.println(mesh.getNodeId());
    }
}

void loop() {
    checkResetButton(); 
    if (meshPrefix != "") {
        mesh.update();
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
            LittleFS.remove(activePath);
            delay(500);
            ESP.restart();
        }
    } else {
        buttonActive = false;
    }
}

void controlRelay(int relayId, bool turnOn) {
    int pin;
    if (relayId == 1) pin = RELAY1_PIN;
    else if (relayId == 2) pin = RELAY2_PIN;
    else if (relayId == 3) pin = RELAY3_PIN;
    else pin = RELAY4_PIN;
    
    int pinState = relayActiveLow ? (turnOn ? LOW : HIGH) : (turnOn ? HIGH : LOW);
    digitalWrite(pin, pinState);
    
    Serial.printf("Relay %d -> %s (Pin State: %d)\n", relayId, turnOn ? "ON" : "OFF", pinState);
    sendStatus(); 
}

void sendStatus() {
    JsonDocument doc;
    doc["topic"] = "relay_status";
    doc["nodeId"] = mesh.getNodeId();
    doc["nodeName"] = nodeName; 
    
    auto getStatus = [&](int p) { return relayActiveLow ? (digitalRead(p) == LOW) : (digitalRead(p) == HIGH); };

    doc["R1"] = getStatus(RELAY1_PIN) ? "ON" : "OFF";
    doc["R2"] = getStatus(RELAY2_PIN) ? "ON" : "OFF";
    doc["R3"] = getStatus(RELAY3_PIN) ? "ON" : "OFF";
    doc["R4"] = getStatus(RELAY4_PIN) ? "ON" : "OFF";

    String str;
    serializeJson(doc, str);
    if (logServerId != 0) mesh.sendSingle(logServerId, str);
    else mesh.sendBroadcast(str);
}

void receivedCallback( uint32_t from, String &msg ) {
    JsonDocument doc;
    if (deserializeJson(doc, msg)) return;
    
    String topic = doc["topic"].as<String>();
    if (topic == "logServer" || topic == "BRIDGE") {
        logServerId = doc["nodeId"];
        Serial.printf("Log Server/Bridge Updated: %u\n", logServerId);
    } else if (topic == "exeNode") {
        size_t targetId = doc["nodeId"];
        // ถ้า targetId เป็น 0 (Broadcast) หรือตรงกับ ID ของเราเอง
        if (targetId == 0 || targetId == mesh.getNodeId()) {
            String cmd = doc["exeCmd"].as<String>();
            cmd.trim();
            cmd.toLowerCase();
            
            Serial.print("Received Command: "); Serial.println(cmd);

            if      (cmd == "r1on")  controlRelay(1, true);
            else if (cmd == "r1off") controlRelay(1, false);
            else if (cmd == "r2on")  controlRelay(2, true);
            else if (cmd == "r2off") controlRelay(2, false);
            else if (cmd == "r3on")  controlRelay(3, true);
            else if (cmd == "r3off") controlRelay(3, false);
            else if (cmd == "r4on")  controlRelay(4, true);
            else if (cmd == "r4off") controlRelay(4, false);
        }
    }
}