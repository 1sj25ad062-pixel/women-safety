# AuraGuard SOS — Futuristic Women Safety Smart System

An innovative, affordable, and realistic Women Safety Smart Device and Companion Mobile Application combining an ESP32-S3 wearable pendant/clip, real-time GPS tracking, GSM/4G LTE emergency SMS & cloud telemetry, local TinyML voice activation, and a 100 dB piezo deterrent alarm.

## Project Structure

- `firmware/auraguard_sos.ino` — Embedded ESP32-S3 firmware supporting SOS button hold detection, I2S MEMS voice keyword activation hook, TinyGPS++ NMEA parsing, SIM800L/A7670C SMS & live location alerts, BLE companion app sync, and dual-tone PWM piezo siren.
- `mobile-app/index.html` — Interactive Companion Mobile App & Hardware Simulator featuring a live animated GPS map, family instant alerts feed, SOS/Voice/Stealth triggers, and Web Audio buzzer simulation.

## Running the Companion App Prototype

Open `mobile-app/index.html` directly in any modern web browser.
