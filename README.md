# HeatingControl
This project is for a Central Heating Controller - it was designed to replace my existing NEST Gen 3 thermostat. The code was written using IDE ver 2.3.8.. ESP32 Core version 3.3.7 (by Espressif Systems). The project consists of 3 units, 1: Base Station - this houses a Nextion 3.2" display, Rotary Encoder and ESP32 C3 Super Mini controller board. 2: Temperature sensing module - This houses a BMP280 teperature/humidity module (Humidity is not used in this project). 3: Relay Station - This houses a 0.96 OLED display, 5v Relay (for switching Boiler), ESP32 C3 Super Mini Controller board. Wifi Credentials should be hard coded within the Base Station code. The two ESP32 C3 controller boards communicate via the ESP_NOW protocol.

This github contains the following...
1. Full Code for the Base Station.
2. Full Code for the Relay Station.
3. Nextion HMI file and supporting fonts / background picture.
4. case STL File for the 3 units.
5. Wiring diagrams for the Base and Relay Stations.

You may modify the code to suit your needs.
