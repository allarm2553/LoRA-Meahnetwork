#include <Arduino.h>
#include "painlessMesh.h"
#include <ArduinoJson.h>
#include <ESPAsyncWebServer.h>
#include <AsyncTCP.h>
#include "LittleFS.h"

// --- Config Hardware ---    
#define LED_PIN     2         
#define RESET_BUTTON 0
#define Control_Pin 5
#define Analog_Pin 34        

// --- Objects ---
painlessMesh  mesh;
Scheduler     userScheduler; 
AsyncWebServer server(80);

// --- Variables for Config ---
String nodeName; // เพิ่มตัวแปรเก็บชื่อโหนด
String meshPrefix, meshPassword;
uint16_t meshPort;

const char* namePath = "/m_name.txt"; // เพิ่ม Path สำหรับเก็บชื่อ
const char* prefixPath = "/m_prefix.txt";
const char* passPath = "/m_pass.txt";
const char* portPath = "/m_port.txt";

size_t bridgeNodeId = 0; 

// --- Functions ---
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

void readAndSendSensor() {
    digitalWrite(Control_Pin, HIGH);
    int analog_in = analogRead(Analog_Pin);
    float moisture = analog_in;

    JsonDocument doc;
    doc["topic"] = "sensor_data";
    doc["nodeId"] = mesh.getNodeId();
    doc["nodeName"] = nodeName; // ส่งชื่อโหนดไปด้วย
    doc["moisture"] = moisture;

    String str;
    serializeJson(doc, str);

    if (bridgeNodeId == 0) {
        mesh.sendBroadcast(str);
    } else {
        mesh.sendSingle(bridgeNodeId, str);
    }
    //digitalWrite(LED_PIN, LOW);
    Serial.println("Sent: " + str);
    //digitalWrite(Control_Pin, LOW);
}

void receivedCallback( uint32_t from, String &msg ) {
    JsonDocument doc;
    if (deserializeJson(doc, msg) != DeserializationError::Ok) return;

    if (doc.containsKey("role") && doc["role"] == "BRIDGE") {
        size_t serverId = doc["nodeId"];
        if (bridgeNodeId != serverId) {
            bridgeNodeId = serverId;
            Serial.printf("Bridge Found: %u\n", bridgeNodeId);
        }
    }
}

Task sensorTask(10000, TASK_FOREVER, []() {
    readAndSendSensor();
});

void setup() {
    Serial.begin(115200);
    pinMode(LED_PIN, OUTPUT);
    pinMode(RESET_BUTTON, INPUT_PULLUP);
    pinMode(Control_Pin, OUTPUT);
    digitalWrite(LED_PIN, HIGH);
    
    if(!LittleFS.begin(true)) return;

    // 1. Load Config
    nodeName = readFile(namePath); // โหลดชื่อโหนด
    meshPrefix = readFile(prefixPath);
    meshPassword = readFile(passPath);
    String portStr = readFile(portPath);
    meshPort = (portStr != "") ? portStr.toInt() : 5555;

    // 2. WiFi Manager Mode
    if(meshPrefix == "" || meshPassword == "" || nodeName == "") {
        WiFi.softAP("SENSOR-NODE-SETUP");

        server.on("/", HTTP_GET, [](AsyncWebServerRequest *request){
            request->send(LittleFS, "/wifimanager.html", "text/html");
        });

        server.on("/", HTTP_POST, [](AsyncWebServerRequest *request) {
            if(request->hasParam("m_name", true)) writeFile(namePath, request->getParam("m_name", true)->value().c_str());
            if(request->hasParam("m_prefix", true)) writeFile(prefixPath, request->getParam("m_prefix", true)->value().c_str());
            if(request->hasParam("m_pass", true)) writeFile(passPath, request->getParam("m_pass", true)->value().c_str());
            if(request->hasParam("m_port", true)) writeFile(portPath, request->getParam("m_port", true)->value().c_str());
            
            request->send(200, "text/plain", "Saved! Device will restart.");
            delay(2000);
            ESP.restart();
        });
        server.begin();
        Serial.println("Config Portal Active at 192.168.4.1");
    } else {
        // 3. Normal Mode
        mesh.setDebugMsgTypes( ERROR | STARTUP ); 
        mesh.init( meshPrefix, meshPassword, &userScheduler, meshPort );
        mesh.onReceive(&receivedCallback);
        
        userScheduler.addTask(sensorTask);
        sensorTask.enable();
        Serial.println("Node: " + nodeName + " is Active!");
    }
}

void loop() {
    if (digitalRead(RESET_BUTTON) == LOW) {
        delay(3000);
        if (digitalRead(RESET_BUTTON) == LOW) {
            LittleFS.remove(namePath);
            LittleFS.remove(prefixPath);
            LittleFS.remove(passPath);
            LittleFS.remove(portPath);
            ESP.restart();
        }
    }
    if (meshPrefix != "") mesh.update();
}