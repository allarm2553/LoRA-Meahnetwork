# LoRa Mesh Network Project (#PIO)

This repository contains the PlatformIO firmware codebases for a hybrid **Wi-Fi Mesh + LoRa Network** IoT system.

## System Architecture

The network consists of:
1. **Gateway Node**: Bridges LoRa (433MHz) signals to the Cloud using Wi-Fi and MQTT.
2. **Server Node (Bridge)**: Acts as a local hub, bridging local Wi-Fi Mesh signals to the long-range LoRa link.
3. **Sensor Nodes**: Collect environmental data (Modbus RTU sensor and Analog Soil Moisture sensor) and broadcast them locally via Wi-Fi Mesh.
4. **Relay Nodes**: Controls physical AC relays. Configurable via local Web configuration portals. Supports manual button controls.

---

# คู่มือการใช้งาน: MQTT Topics, Commands และเซนเซอร์ (Developer Reference Manual)

เอกสารส่วนนี้สรุปการทำงานของระบบโปรโตคอลการควบคุมและการดึงข้อมูลผ่านทาง **MQTT และ LoRa-Mesh** สำหรับนักพัฒนาโปรแกรมหรือระบบหลังบ้าน (Dashboard)

---

## 1. การควบคุมรีเลย์ (Relay Control Commands)

ในการสั่งการเปิด/ปิดสวิตช์รีเลย์ของแต่ละโหนดปลายทางจากระบบคลาวด์/แดชบอร์ด ให้ส่งคำสั่งผ่านช่องทาง MQTT ดังนี้:

### MQTT Topic สั่งการ
`gateway/<gateway_chip_id>/command`
*หมายเหตุ: `<gateway_chip_id>` คือรหัส Chip ID ของตัว Gateway Node (แสดงอยู่บนหน้าจอ OLED ของตัวเกตเวย์)*

### รูปแบบโครงสร้างข้อความ JSON (MQTT Command Payload)
```json
{
  "topic": "exeNode",
  "nodeId": 24681357,
  "exeCmd": "r1on"
}
```

### รายละเอียดตัวแปรใน JSON:
*   `topic`: บังคับให้เป็น `"exeNode"` เพื่อระบุว่าเป็นคำสั่งประมวลผลปลายโหนด
*   `nodeId`: รหัสประจำตัวชิป (Unique Mesh Node ID) ของบอร์ดรีเลย์ที่ต้องการควบคุม
    *   *หมายเหตุ:* หากต้องการสั่งให้ **บอร์ดรีเลย์ทุกตัวในเครือข่ายทำงานพร้อมกัน** ให้ใส่ค่าเป็น `0`
*   `exeCmd`: คำสั่งสลับสถานะรีเลย์ (ไม่ระบุตัวพิมพ์เล็ก/ใหญ่) โดยมีคำสั่งที่สามารถใช้ได้ดังนี้:

| ช่องรีเลย์ | คำสั่งเปิด (ON) | คำสั่งปิด (OFF) |
| :--- | :--- | :--- |
| **รีเลย์ช่อง 1 (OUT 1)** | `"r1on"` | `"r1off"` |
| **รีเลย์ช่อง 2 (OUT 2)** | `"r2on"` | `"r2off"` |
| **รีเลย์ช่อง 3 (OUT 3)** | `"r3on"` | `"r3off"` |
| **รีเลย์ช่อง 4 (OUT 4)** | `"r4on"` | `"r4off"` |

---

## 2. การดึงสถานะรีเลย์ล่าสุด (Relay Status Feedback)

เมื่อโหนดรีเลย์เปลี่ยนสถานะ (เกิดจากการกดปุ่มแบบแมนนวลหรือสั่งผ่านเครือข่าย) หรือส่งข้อมูล Heartbeat ทุก ๆ 30 วินาที ระบบจะ Publish สถานะล่าสุดของเอาต์พุตที่เปิดใช้งานกลับมาทาง MQTT:

### MQTT Topic รับสถานะ
`gateway/<gateway_chip_id>/rx`

### ตัวอย่างรูปแบบโครงสร้าง JSON (Relay Status Payload)
```json
{
  "gateway_id": "DE34A812C45F",
  "rssi": -45.0,
  "node_payload": {
    "topic": "relay_status",
    "nodeId": 24681357,
    "nodeName": "Relay-Node-01",
    "R1": "ON",
    "R2": "OFF",
    "R3": "OFF",
    "R4": "OFF"
  }
}
```
*   `gateway_id`: รหัส Chip ID ของ Gateway ที่ทำหน้าที่เป็นสะพานรับวิทยุ LoRa
*   `rssi`: ความแรงสัญญาณวิทยุ LoRa (หน่วย dBm)
*   `node_payload`: ข้อมูลดิบที่รับมาจาก Mesh
    *   `R1` - `R4`: สถานะปัจจุบันของรีเลย์ในแต่ละขา (`ON`/`OFF`) *หมายเหตุ: หากช่องใดถูกตั้งเป็น "ไม่ใช้งาน" คีย์ตัวแปรนั้นจะไม่มีการส่งออกมา เพื่อความประหยัดแพ็กเกจ*

---

## 3. การดึงค่าจากเซนเซอร์ตรวจวัด (Retrieving Sensor Readings)

โหนดตรวจวัดต่าง ๆ จะส่งข้อมูลเซนเซอร์ในรูปแบบข้อความ JSON ออกมาทุก ๆ 10 วินาที โดยข้อความจะเดินทางจาก Wi-Fi Mesh $\rightarrow$ LoRa $\rightarrow$ MQTT ออกมาทาง Topic ตัวรับเดียวกัน:

### MQTT Topic รับข้อมูลเซนเซอร์
`gateway/<gateway_chip_id>/rx`

### 3.1 บอร์ดวัดค่าความชื้นสัมพัทธ์และอุณหภูมิ (Sensor Modbus RTU)
เมื่อโหนด Modbus อ่านค่าจากเซนเซอร์ RS485 สำเร็จ ข้อมูลจะส่งออกมาในรูปแบบ JSON:
```json
{
  "gateway_id": "DE34A812C45F",
  "rssi": -52.0,
  "node_payload": {
    "topic": "sensor_data",
    "nodeId": 12345678,
    "nodeName": "Sensor-Modbus-01",
    "temp_c": 28.5,
    "humi_rh": 65.2
  }
}
```
*   `temp_c`: ค่าอุณหภูมิในหน่วยองศาเซลเซียส (°C)
*   `humi_rh`: ค่าความชื้นสัมพัทธ์ในหน่วยเปอร์เซ็นต์ (%RH)
*   *หมายเหตุ:* หากเซนเซอร์ชำรุดหรือสาย Modbus หลุด ค่าจะถูกส่งเป็น `0`

### 3.2 บอร์ดวัดค่าความชื้นในดิน (Sensor Moisture Analog)
เมื่อโหนดเซนเซอร์ความชื้นในดินประมวลผลผ่านสัญญาณอนาล็อกเสร็จสิ้น:
```json
{
  "gateway_id": "DE34A812C45F",
  "rssi": -60.0,
  "node_payload": {
    "topic": "sensor_data",
    "nodeId": 87654321,
    "nodeName": "Sensor-Soil-01",
    "moisture": 450.0
  }
}
```
*   `moisture`: ค่าความชื้นในดินแบบอนาล็อก (ค่าดิบ 12-bit ADC จาก ESP32 อยู่ในย่าน 0 - 4095)
    *   *ยิ่งค่าน้อย* แสดงว่าดินยิ่งมีความแห้ง (ความนำไฟฟ้าต่ำ)
    *   *ยิ่งค่ามาก* แสดงว่าดินมีความชื้นสูง (ความนำไฟฟ้าสูง)
