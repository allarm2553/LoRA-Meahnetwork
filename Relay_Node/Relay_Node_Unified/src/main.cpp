#include <Arduino.h>
#include "painlessMesh.h"
#include <ArduinoJson.h>
#include <ESPAsyncWebServer.h>
#include <AsyncTCP.h>
#include "LittleFS.h"

// --- Configuration Constants ---
#define NUM_OUTPUTS  4
#define RESET_BUTTON 0     

// --- Default Hardwired Pins (For Backwards Compatibility) ---
const int DEFAULT_BUTTON_PINS[NUM_OUTPUTS] = {25, 26, 32, 33};
const int DEFAULT_LED_PINS[NUM_OUTPUTS] = {27, 14, 12, 13};
const unsigned long debounceDelay = 50; 

// --- Struct to hold Output Configuration ---
struct OutputConfig {
    int pin = -1;
    bool activeLow = true;
    bool state = false;
    
    int buttonPin = -1;
    int ledPin = -1;
    
    int lastButtonState = HIGH;
    int btnState = HIGH;
    unsigned long lastDebounceTime = 0;
};

// --- Objects ---
Scheduler userScheduler; 
painlessMesh mesh;
AsyncWebServer server(80);

// --- Config Variables ---
String nodeName; 
String meshPrefix, meshPassword;
uint16_t meshPort;
OutputConfig outputs[NUM_OUTPUTS];

size_t logServerId = 0;
unsigned long buttonPressStart = 0;
bool buttonActive = false;
bool configMode = false;

// --- Function Prototypes ---
void receivedCallback(uint32_t from, String &msg);
void sendStatus(); 
void handleManualButtons();
void controlRelay(int relayId, bool turnOn);
void checkResetButton();
bool loadConfig();
void resolveHardwareConflicts();

void sendStatus() {
    JsonDocument doc;
    doc["topic"] = "relay_status";
    doc["nodeId"] = mesh.getNodeId();
    doc["nodeName"] = nodeName; 
    
    for (int i = 0; i < NUM_OUTPUTS; i++) {
        if (outputs[i].pin != -1) {
            String rKey = "R" + String(i + 1);
            doc[rKey] = outputs[i].state ? "ON" : "OFF";
        }
    }

    String str;
    serializeJson(doc, str);
    if (logServerId != 0) {
        mesh.sendSingle(logServerId, str);
        Serial.println("[Mesh TX Unicast]: " + str);
    } else {
        mesh.sendBroadcast(str);
        Serial.println("[Mesh TX Broadcast]: " + str);
    }
}

void controlRelay(int relayId, bool turnOn) {
    if (relayId < 0 || relayId >= NUM_OUTPUTS || outputs[relayId].pin == -1) return;
    
    outputs[relayId].state = turnOn;
    int pinState = outputs[relayId].activeLow ? (turnOn ? LOW : HIGH) : (turnOn ? HIGH : LOW);
    digitalWrite(outputs[relayId].pin, pinState);
    
    if (outputs[relayId].ledPin != -1) {
        digitalWrite(outputs[relayId].ledPin, turnOn ? LOW : HIGH); 
    }
    
    Serial.printf("Relay %d -> %s (GPIO %d set to %s)\n", 
                  relayId + 1, turnOn ? "ON" : "OFF", outputs[relayId].pin, pinState == LOW ? "LOW" : "HIGH");
    
    sendStatus(); 
}

void handleManualButtons() {
    unsigned long now = millis();
    for (int i = 0; i < NUM_OUTPUTS; i++) {
        if (outputs[i].pin != -1 && outputs[i].buttonPin != -1) {
            int reading = digitalRead(outputs[i].buttonPin);
            if (reading != outputs[i].lastButtonState) {
                outputs[i].lastDebounceTime = now;
            }
            if ((now - outputs[i].lastDebounceTime) > debounceDelay) {
                if (reading != outputs[i].btnState) {
                    outputs[i].btnState = reading;
                    if (outputs[i].btnState == LOW) {
                        controlRelay(i, !outputs[i].state);
                    }
                }
            }
            outputs[i].lastButtonState = reading;
        }
    }
}

void receivedCallback(uint32_t from, String &msg) {
    JsonDocument doc;
    if (deserializeJson(doc, msg)) return;
    String topic = doc["topic"].as<String>();
    
    if (topic == "logServer" || topic == "BRIDGE") {
        logServerId = doc["nodeId"];
        Serial.printf("Log Server/Bridge Updated: %u\n", logServerId);
    } else if (topic == "exeNode") {
        size_t targetId = doc["nodeId"];
        if (targetId == 0 || targetId == mesh.getNodeId()) {
            String cmd = doc["exeCmd"].as<String>();
            cmd.trim();
            cmd.toLowerCase();
            
            Serial.print("Received Command: "); Serial.println(cmd);

            for (int i = 0; i < NUM_OUTPUTS; i++) {
                if (outputs[i].pin != -1) {
                    String onCmd = "r" + String(i + 1) + "on";
                    String offCmd = "r" + String(i + 1) + "off";
                    if (cmd == onCmd) {
                        controlRelay(i, true);
                    } else if (cmd == offCmd) {
                        controlRelay(i, false);
                    }
                }
            }
        }
    }
}

Task heartbeatTask(30000, TASK_FOREVER, []() {
    sendStatus();
});

bool loadConfig() {
    if (!LittleFS.exists("/config.json")) return false;
    
    File file = LittleFS.open("/config.json", "r");
    if (!file) return false;
    
    JsonDocument doc;
    DeserializationError error = deserializeJson(doc, file);
    file.close();
    
    if (error) {
        Serial.println("JSON parse error!");
        return false;
    }
    
    nodeName = doc["m_name"] | "";
    meshPrefix = doc["m_prefix"] | "";
    meshPassword = doc["m_pass"] | "";
    meshPort = doc["m_port"] | 5555;
    
    JsonArray outputsArr = doc["outputs"].as<JsonArray>();
    int i = 0;
    for (JsonObject outVal : outputsArr) {
        if (i >= NUM_OUTPUTS) break;
        outputs[i].pin = outVal["pin"] | -1;
        outputs[i].activeLow = outVal["active_low"].is<bool>() ? outVal["active_low"].as<bool>() : true;
        outputs[i].buttonPin = outVal["sw_pin"].is<int>() ? outVal["sw_pin"].as<int>() : DEFAULT_BUTTON_PINS[i];
        i++;
    }
    
    return (meshPrefix != "" && nodeName != "");
}

void resolveHardwareConflicts() {
    for (int i = 0; i < NUM_OUTPUTS; i++) {
        outputs[i].ledPin = DEFAULT_LED_PINS[i];
        
        // Check if button pin is used as relay output anywhere
        if (outputs[i].buttonPin != -1) {
            for (int j = 0; j < NUM_OUTPUTS; j++) {
                if (outputs[j].pin != -1 && outputs[j].pin == outputs[i].buttonPin) {
                    Serial.printf("[Conflict] Button %d (GPIO %d) is used as Relay output on channel %d. Disabling Button.\n", 
                                  i + 1, outputs[i].buttonPin, j + 1);
                    outputs[i].buttonPin = -1;
                    break;
                }
            }
        }
        
        // Check if LED pin is used as relay output anywhere
        if (outputs[i].ledPin != -1) {
            for (int j = 0; j < NUM_OUTPUTS; j++) {
                if (outputs[j].pin != -1 && outputs[j].pin == outputs[i].ledPin) {
                    Serial.printf("[Conflict] LED %d (GPIO %d) is used as Relay output on channel %d. Disabling LED.\n", 
                                  i + 1, outputs[i].ledPin, j + 1);
                    outputs[i].ledPin = -1;
                    break;
                }
            }
        }
    }
}

void setup() {
    Serial.begin(115200);
    pinMode(RESET_BUTTON, INPUT_PULLUP);
    
    // Initialize default buttons and LEDs
    for (int i = 0; i < NUM_OUTPUTS; i++) {
        outputs[i].buttonPin = DEFAULT_BUTTON_PINS[i];
        outputs[i].ledPin = DEFAULT_LED_PINS[i];
    }
    
    if (!LittleFS.begin(true)) {
        Serial.println("LittleFS Mount Failed!");
        return;
    }
    
    bool hasConfig = loadConfig();
    
    if (!hasConfig) {
        configMode = true;
        WiFi.softAP("RELAY-CONFIG-NODE");
        Serial.println("\n--- CONFIGURATION MODE ---");
        Serial.print("IP Address: "); Serial.println(WiFi.softAPIP());
        
        server.on("/", HTTP_GET, [](AsyncWebServerRequest *request) {
            request->send(LittleFS, "/wifimanager.html", "text/html");
        });
        
        server.on("/", HTTP_POST, [](AsyncWebServerRequest *request) {
            JsonDocument doc;
            if (request->hasParam("m_name", true)) doc["m_name"] = request->getParam("m_name", true)->value();
            if (request->hasParam("m_prefix", true)) doc["m_prefix"] = request->getParam("m_prefix", true)->value();
            if (request->hasParam("m_pass", true)) doc["m_pass"] = request->getParam("m_pass", true)->value();
            if (request->hasParam("m_port", true)) doc["m_port"] = request->getParam("m_port", true)->value().toInt();
            
            JsonArray outputsArr = doc["outputs"].to<JsonArray>();
            for (int i = 1; i <= NUM_OUTPUTS; i++) {
                String pinKey = "out" + String(i) + "_pin";
                String activeKey = "out" + String(i) + "_active";
                String swKey = "out" + String(i) + "_sw";
                
                int pinVal = -1;
                int activeVal = 1;
                int swVal = -1;
                
                if (request->hasParam(pinKey, true)) {
                    pinVal = request->getParam(pinKey, true)->value().toInt();
                }
                if (request->hasParam(activeKey, true)) {
                    activeVal = request->getParam(activeKey, true)->value().toInt();
                }
                if (request->hasParam(swKey, true)) {
                    swVal = request->getParam(swKey, true)->value().toInt();
                }
                
                JsonObject outObj = outputsArr.add<JsonObject>();
                outObj["pin"] = pinVal;
                outObj["active_low"] = (activeVal == 1);
                outObj["sw_pin"] = swVal;
            }
            
            File file = LittleFS.open("/config.json", "w");
            if (file) {
                serializeJson(doc, file);
                file.close();
                request->send(200, "text/plain", "Configuration Saved. Restarting...");
            } else {
                request->send(500, "text/plain", "Failed to save configuration.");
            }
            
            delay(2000);
            ESP.restart();
        });
        
        server.serveStatic("/", LittleFS, "/");
        server.begin();
    } else {
        // Resolve default buttons and LEDs overlap conflicts
        resolveHardwareConflicts();
        
        // Initialize enabled output relay pins
        for (int i = 0; i < NUM_OUTPUTS; i++) {
            if (outputs[i].pin != -1) {
                pinMode(outputs[i].pin, OUTPUT);
                int offState = outputs[i].activeLow ? HIGH : LOW;
                digitalWrite(outputs[i].pin, offState);
                
                if (outputs[i].buttonPin != -1) {
                    pinMode(outputs[i].buttonPin, INPUT_PULLUP);
                }
                if (outputs[i].ledPin != -1) {
                    pinMode(outputs[i].ledPin, OUTPUT);
                    digitalWrite(outputs[i].ledPin, HIGH); // LED OFF by default (Active Low LED)
                }
                
                Serial.printf("Output %d initialized on GPIO %d (Active %s, Button Pin: %d, LED Pin: %d)\n", 
                              i + 1, outputs[i].pin, outputs[i].activeLow ? "LOW" : "HIGH", 
                              outputs[i].buttonPin, outputs[i].ledPin);
            }
        }
        
        // Start mesh
        mesh.setDebugMsgTypes(ERROR | STARTUP | CONNECTION);
        mesh.init(meshPrefix, meshPassword, &userScheduler, meshPort);
        mesh.onReceive(&receivedCallback);
        
        userScheduler.addTask(heartbeatTask);
        heartbeatTask.enable();
        
        Serial.printf("Relay Node [%s] online!\n", nodeName.c_str());
        Serial.printf("Node ID: %u\n", mesh.getNodeId());
    }
}

void checkResetButton() {
    if (digitalRead(RESET_BUTTON) == LOW) {
        if (!buttonActive) {
            buttonActive = true;
            buttonPressStart = millis();
            Serial.println("\n[Reset] Reset button held. Keeping pressed for 3s will wipe configuration...");
        }
        unsigned long duration = millis() - buttonPressStart;
        if (duration >= 3000) {
            Serial.println("[Reset] Wiping configuration and restarting...");
            LittleFS.remove("/config.json");
            delay(1000);
            ESP.restart();
        }
    } else {
        if (buttonActive) {
            buttonActive = false;
            Serial.println("[Reset] Cancelled.");
        }
    }
}

void loop() {
    checkResetButton();
    if (!configMode && meshPrefix != "") {
        mesh.update();
        handleManualButtons();
    }
}
