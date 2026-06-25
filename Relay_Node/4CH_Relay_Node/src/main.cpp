#include <Arduino.h>
#include <Arduino.h>
#include "painlessMesh.h"
#include <ArduinoJson.h>
#include <ESPAsyncWebServer.h>
#include <AsyncTCP.h>
#include "LittleFS.h"

// --- Config Hardware Pins (ขยายเป็น 4 ตัว) ---
#define RELAY1_PIN   19   
#define RELAY2_PIN   5   
#define RELAY3_PIN   18  // เพิ่มขา Relay 3
#define RELAY4_PIN   17  // เพิ่มขา Relay 4

#define BUTTON1_PIN  25   
#define BUTTON2_PIN  26   
#define BUTTON3_PIN  32  // เพิ่มขาปุ่ม 3
#define BUTTON4_PIN  33  // เพิ่มขาปุ่ม 4

#define RESET_BUTTON 0     

// --- เพิ่มขา LED สำหรับสวิตช์ (Active Low) ---
#define LED1_PIN     27   
#define LED2_PIN     14   
#define LED3_PIN     12  // เพิ่มขา LED 3
#define LED4_PIN     13  // เพิ่มขา LED 4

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

// --- State Variables (ขยายเป็น 4 ชุด) ---
unsigned long lastDebounceTime1 = 0, lastDebounceTime2 = 0, lastDebounceTime3 = 0, lastDebounceTime4 = 0;
const unsigned long debounceDelay = 50; 
int lastButtonState1 = HIGH, lastButtonState2 = HIGH, lastButtonState3 = HIGH, lastButtonState4 = HIGH;
int btnState1 = HIGH, btnState2 = HIGH, btnState3 = HIGH, btnState4 = HIGH;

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
    
    // ตั้งค่า Pin ทั้ง 4 ชุด
    pinMode(RELAY1_PIN, OUTPUT); pinMode(RELAY2_PIN, OUTPUT);
    pinMode(RELAY3_PIN, OUTPUT); pinMode(RELAY4_PIN, OUTPUT);
    
    pinMode(LED1_PIN, OUTPUT); pinMode(LED2_PIN, OUTPUT);
    pinMode(LED3_PIN, OUTPUT); pinMode(LED4_PIN, OUTPUT);
    
    pinMode(BUTTON1_PIN, INPUT_PULLUP); pinMode(BUTTON2_PIN, INPUT_PULLUP);
    pinMode(BUTTON3_PIN, INPUT_PULLUP); pinMode(BUTTON4_PIN, INPUT_PULLUP);
    
    pinMode(RESET_BUTTON, INPUT_PULLUP);

    if(!LittleFS.begin(true)) return;

    nodeName = readFile(namePath);
    meshPrefix = readFile(prefixPath);
    meshPassword = readFile(passPath);
    String portStr = readFile(portPath);
    meshPort = (portStr != "") ? portStr.toInt() : 5555;
    
    String activeStr = readFile(activePath);
    relayActiveLow = (activeStr == "0") ? false : true; 

    int OFF_STATE = relayActiveLow ? HIGH : LOW;
    digitalWrite(RELAY1_PIN, OFF_STATE); digitalWrite(RELAY2_PIN, OFF_STATE);
    digitalWrite(RELAY3_PIN, OFF_STATE); digitalWrite(RELAY4_PIN, OFF_STATE);
    
    digitalWrite(LED1_PIN, HIGH); digitalWrite(LED2_PIN, HIGH);
    digitalWrite(LED3_PIN, HIGH); digitalWrite(LED4_PIN, HIGH);

    if(meshPrefix == "" || meshPassword == "" || nodeName == "") {
        const char* apSSID = "RELAY-CONFIG-NODE";
        WiFi.softAP(apSSID);

        Serial.println("\n--- Entering Config Mode ---");
        Serial.print("SSID: "); Serial.println(apSSID);
        Serial.print("IP Address: "); Serial.println(WiFi.softAPIP());
        Serial.println("Please connect to the WiFi and open your browser.");
        Serial.println("----------------------------\n");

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
            
            request->send(200, "text/plain", "Relay Node Config Saved. Restarting...");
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
            LittleFS.remove(activePath);
            delay(500);
            ESP.restart();
        }
    } else {
        buttonActive = false;
    }
}

void controlRelay(int relayId, bool turnOn) {
    int pin, ledPin;
    if (relayId == 1) { pin = RELAY1_PIN; ledPin = LED1_PIN; }
    else if (relayId == 2) { pin = RELAY2_PIN; ledPin = LED2_PIN; }
    else if (relayId == 3) { pin = RELAY3_PIN; ledPin = LED3_PIN; }
    else { pin = RELAY4_PIN; ledPin = LED4_PIN; }
    
    int pinState = relayActiveLow ? (turnOn ? LOW : HIGH) : (turnOn ? HIGH : LOW);
    digitalWrite(pin, pinState);
    digitalWrite(ledPin, turnOn ? LOW : HIGH); 
    
    Serial.printf("Relay %d -> %s\n", relayId, turnOn ? "ON" : "OFF");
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

void handleManualButtons() {
    auto processBtn = [&](int btnPin, int relayPin, int relayId, int &lastState, int &btnState, unsigned long &lastTime) {
        int reading = digitalRead(btnPin);
        if (reading != lastState) lastTime = millis();
        if ((millis() - lastTime) > debounceDelay) {
            if (reading != btnState) {
                btnState = reading;
                if (btnState == LOW) {
                    bool current = relayActiveLow ? (digitalRead(relayPin) == LOW) : (digitalRead(relayPin) == HIGH);
                    controlRelay(relayId, !current);
                }
            }
        }
        lastState = reading;
    };

    processBtn(BUTTON1_PIN, RELAY1_PIN, 1, lastButtonState1, btnState1, lastDebounceTime1);
    processBtn(BUTTON2_PIN, RELAY2_PIN, 2, lastButtonState2, btnState2, lastDebounceTime2);
    processBtn(BUTTON3_PIN, RELAY3_PIN, 3, lastButtonState3, btnState3, lastDebounceTime3);
    processBtn(BUTTON4_PIN, RELAY4_PIN, 4, lastButtonState4, btnState4, lastDebounceTime4);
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
            else if (cmd == "r3on")  controlRelay(3, true);
            else if (cmd == "r3off") controlRelay(3, false);
            else if (cmd == "r4on")  controlRelay(4, true);
            else if (cmd == "r4off") controlRelay(4, false);
        }
    }
}