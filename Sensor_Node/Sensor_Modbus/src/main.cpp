#include <Arduino.h>
#include "painlessMesh.h"
#include <ArduinoJson.h>
#include <ESPAsyncWebServer.h>
#include <AsyncTCP.h>
#include "LittleFS.h"
#include <ModbusMaster.h>

// --- Objects ---
ModbusMaster sensor;
painlessMesh  mesh;
Scheduler     userScheduler; 
AsyncWebServer server(80);

// --- Global Config Variables ---
String nodeName, meshPrefix, meshPassword;
uint16_t meshPort;
uint8_t mbSlaveId;
uint16_t mbStartAddr;
int mbRxPin, mbTxPin;
bool isConfigMode = false;

// --- File Paths ---
const char* pathName = "/m_name.txt";
const char* pathPrefix = "/m_prefix.txt";
const char* pathPass = "/m_pass.txt";
const char* pathPort = "/m_port.txt";
const char* pathMbId = "/mb_id.txt";
const char* pathMbAddr = "/mb_addr.txt";
const char* pathMbRx = "/mb_rx.txt";
const char* pathMbTx = "/mb_tx.txt";

// --- Helper Functions ---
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
    float temp_c = NAN, humi_rh = NAN;
    // อ่านค่าตาม Address ที่ตั้งไว้
    uint8_t result = sensor.readInputRegisters(mbStartAddr, 2); 

    if (result == sensor.ku8MBSuccess) {
        temp_c = sensor.getResponseBuffer(0) / 10.0;
        humi_rh = sensor.getResponseBuffer(1) / 10.0;
    }

    JsonDocument doc;
    doc["topic"] = "sensor_data";
    doc["nodeId"] = mesh.getNodeId();
    doc["nodeName"] = nodeName;
    doc["temp_c"] = isnan(temp_c) ? 0 : temp_c;
    doc["humi_rh"] = isnan(humi_rh) ? 0 : humi_rh;

    String str;
    serializeJson(doc, str);
    mesh.sendBroadcast(str);
    Serial.println("Sent: " + str);
}

Task sensorTask(10000, TASK_FOREVER, &readAndSendSensor);

void setup() {
    Serial.begin(115200);
    pinMode(2, OUTPUT); // LED
    pinMode(0, INPUT_PULLUP); // Reset Button
    
    if(!LittleFS.begin(true)) return;

    // --- Load All Configs ---
    nodeName = readFile(pathName);
    meshPrefix = readFile(pathPrefix);
    meshPassword = readFile(pathPass);
    meshPort = readFile(pathPort).toInt();
    mbSlaveId = (readFile(pathMbId) == "") ? 1 : readFile(pathMbId).toInt();
    mbStartAddr = readFile(pathMbAddr).toInt();
    mbRxPin = (readFile(pathMbRx) == "") ? 16 : readFile(pathMbRx).toInt();
    mbTxPin = (readFile(pathMbTx) == "") ? 17 : readFile(pathMbTx).toInt();

    if(meshPrefix == "" || nodeName == "") {
        isConfigMode = true;
        WiFi.softAP("SENSOR-NODE-SETUP", "12345678");

        Serial.println("\n--- CONFIGURATION MODE ---");
        Serial.println("SSID: SENSOR-NODE-SETUP");
        Serial.println("PASS: 12345678");
        Serial.println("IP  : 192.168.4.1");
        Serial.println("--------------------------");

        server.on("/", HTTP_GET, [](AsyncWebServerRequest *request){
            request->send(LittleFS, "/wifimanager.html", "text/html");
        });

        server.on("/", HTTP_POST, [](AsyncWebServerRequest *request) {
            if(request->hasParam("m_name", true)) writeFile(pathName, request->getParam("m_name", true)->value().c_str());
            if(request->hasParam("m_prefix", true)) writeFile(pathPrefix, request->getParam("m_prefix", true)->value().c_str());
            if(request->hasParam("m_pass", true)) writeFile(pathPass, request->getParam("m_pass", true)->value().c_str());
            if(request->hasParam("m_port", true)) writeFile(pathPort, request->getParam("m_port", true)->value().c_str());
            if(request->hasParam("mb_id", true)) writeFile(pathMbId, request->getParam("mb_id", true)->value().c_str());
            if(request->hasParam("mb_addr", true)) writeFile(pathMbAddr, request->getParam("mb_addr", true)->value().c_str());
            if(request->hasParam("mb_rx", true)) writeFile(pathMbRx, request->getParam("mb_rx", true)->value().c_str());
            if(request->hasParam("mb_tx", true)) writeFile(pathMbTx, request->getParam("mb_tx", true)->value().c_str());
            
            request->send(200, "text/plain", "Saved! Restarting...");
            delay(2000); ESP.restart();
        });
        server.begin();
    } else {
        // --- Normal Mode: Init Modbus & Mesh ---
        Serial2.begin(9600, SERIAL_8N1, mbRxPin, mbTxPin);
        sensor.begin(mbSlaveId, Serial2);

        mesh.setDebugMsgTypes( ERROR | STARTUP ); 
        mesh.init( meshPrefix, meshPassword, &userScheduler, meshPort );
        
        userScheduler.addTask(sensorTask);
        sensorTask.enable();
        Serial.println("Node: " + nodeName + " is Online!");
    }
}

void loop() {
    if (!isConfigMode && meshPrefix != "") mesh.update();

    // Factory Reset (Hold 3s)
    if (digitalRead(0) == LOW) {
        delay(100);
        unsigned long start = millis();
        while(digitalRead(0) == LOW) {
            if (millis() - start > 3000) {
                LittleFS.format();
                Serial.println("Factory Reset Done!");
                ESP.restart();
            }
        }
    }
}