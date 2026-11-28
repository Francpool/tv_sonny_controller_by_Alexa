# Smart IR Remote Control for Sony TV (ESP8266 + SinricPro + Alexa)

> **Language / Idioma:** [English](#english-documentation) | [Español](#documentación-en-español)

---

## English Documentation

This project turns a conventional Sony television into a smart voice-controlled device using **Amazon Alexa** and the **SinricPro** IoT platform, powered by an **ESP8266** microcontroller (NodeMCU / Wemos D1 Mini) and an infrared (IR) transmitter LED implementing the **12-bit Sony SIRC** protocol.

### Table of Contents
1. [Key Features](#key-features)
2. [Hardware Requirements & Wiring](#hardware-requirements--wiring)
3. [Software Dependencies](#software-dependencies)
4. [Critical Patch in SinricPro Library (`ChannelController.h`)](#critical-patch-in-sinricpro-library-channelcontrollerh)
5. [Code Architecture & How It Works](#code-architecture--how-it-works)
6. [Setup & Installation](#setup--installation)
7. [Supported Voice Commands](#supported-voice-commands)
8. [Troubleshooting & Diagnostics](#troubleshooting--diagnostics)

### Key Features
- **Full Voice Control:** Power ON/OFF (`Power`), relative and absolute volume adjustment (`Volume`), mute toggle (`Mute`), sequential channel skipping (`CH+` / `CH-`), and direct numeric channel tuning (`0-9`).
- **Non-Blocking Execution Queue:** Decouples incoming WebSocket messages from 40 kHz IR pulse transmission so the `ACK` packet reaches Amazon's servers immediately, preventing Alexa timeout errors (*"Device is unresponsive"*).
- **Anti-Ghost Reconnection Protection:** Disables cloud state restoration (`SinricPro.restoreDeviceStates(false)`) and enforces a **3-second** (`3000 ms`) safety window (`sinricConnectedAt`) after reconnection to prevent unintended TV power toggles.
- **Stable RF & Low-Memory WebSocket Link:** Combines `SINRICPRO_NOSSL` (port 80) with fixed `802.11g` modulation (`WIFI_PHY_MODE_11G`), `WIFI_NONE_SLEEP`, and native WebSocket ping/pong framing without disruptive manual socket resets.
- **Clean IR Output Reset:** Reinitializes `IrSender.begin()` per burst and explicitly pulls `IR_SEND_PIN` back to `LOW` afterward to prevent `Timer1` lockups or continuous IR LED draw.

### Hardware Requirements & Wiring

#### Components Needed
- **Microcontroller:** ESP8266-based board (NodeMCU v2/v3 or Wemos D1 Mini).
- **Infrared Emitter:** 1x 940 nm IR LED (e.g., TSAL6200 or salvaged from an old remote).
- **Driver Transistor (Recommended):** 1x NPN transistor (2N2222 or BC547) to maximize IR transmission range.
- **Resistors:**
  - $R_1 = 1\text{ k}\Omega$ (between the ESP8266 GPIO pin and the transistor base).
  - $R_2 = 100\text{ }\Omega$ (current-limiting resistor for the IR LED).
- **Power Supply & Stabilization:** Dedicated **$5\text{ V} / 1\text{ A}$** wall adapter (plus an optional $100\text{ }\mu\text{F}$ to $470\text{ }\mu\text{F}$ electrolytic capacitor across `3V3` and `GND` to absorb Wi-Fi TX current spikes).

#### Wiring Diagram
> **Output Pin Note:** The `IRremote` library uses the default pin defined in `PinDefinitionsAndMore.h` (typically **GPIO 4 / D2** on NodeMCU/Wemos D1 Mini boards).

```text
  ESP8266 (NodeMCU)                 IR Power Driver Stage
  +---------------+
  |           3V3 |o---------------------[ R2: 100 Ω ]-----|>|----- (Collector 2N2222)
  |               |                                      IR LED
  |    GPIO 4 (D2)|o-----[ R1: 1 kΩ ]--------------------(Base 2N2222)
  |               |
  |           GND |o-------------------------------------(Emitter 2N2222)
  +---------------+
```

#### Pinout Table
| ESP8266 Pin | Function | Connection |
| :--- | :--- | :--- |
| **3V3 / VIN** | Positive power supply | IR LED Anode (+) through a $100\text{ }\Omega$ resistor |
| **GPIO 4 (D2)** | Modulated IR signal (40 kHz) | NPN transistor Base through a $1\text{ k}\Omega$ resistor |
| **GND** | Common ground | NPN transistor Emitter and power supply ground |

*Mounting & RF tip:* Rear metal shielding plates on TVs strongly attenuate 2.4 GHz Wi-Fi signals. Place the ESP8266 at least 20–30 cm away from the TV chassis (or closer to your router/access point) and extend only the two wires going to the IR LED—it works reliably with wires up to 1.5 meters long without signal loss.

### Software Dependencies
Install the following libraries from the Arduino IDE Library Manager:
1. **ESP8266 Board Package** (v3.1.2 or higher).
2. **SinricPro** (v5.1.1 or higher) + dependencies (`WebSockets` and `ArduinoJson`).
3. **IRremote** by Armin Joachimsmeyer (v4.x).

### Critical Patch in SinricPro Library (`ChannelController.h`)

#### Why was it necessary to modify the original library?
When you ask Alexa *"Change channel to 5 on TV"*, the Alexa Skill sends a JSON payload to SinricPro where the channel number arrives as a **JSON integer** (`"channel": 5` or inside the `channelMetadata` object) instead of a text string (`"5"`).

In the standard version of `SinricPro`, the `ChannelController.h` handler only checks if the field is a `const char*` / `String` (`.is<const char*>()`). Upon receiving an integer type, the original validation fails silently and **never triggers** the `onChangeChannelNumber` or `onChangeChannel` callback.

#### What was modified?
1. Locate your Arduino libraries folder:
   - **Windows:** `Documents\Arduino\libraries\SinricPro\src\Capabilities\ChannelController.h`
   - **macOS / Linux:** `~/Arduino/libraries/SinricPro/src/Capabilities/ChannelController.h`
2. Inside the `changeChannel` handler in `ChannelController.h`, support was added to evaluate and extract integer values (`.is<int>()` / `.as<int>()`) when the received JSON field is not a string, properly forwarding it to `changeChannelNumberCallback`:

```cpp
// Conceptual snippet of the validation added to ChannelController.h:
if (request["value"]["channel"].containsKey("number")) {
  if (request["value"]["channel"]["number"].is<int>()) {
    int channelNumber = request["value"]["channel"]["number"].as<int>();
    if (changeChannelNumberCallback) {
      success = changeChannelNumberCallback(deviceId, channelNumber, channelName);
    }
  } else if (request["value"]["channel"]["number"].is<const char*>()) {
    // Original string-based handling
    ...
  }
}
```
*(Note: If you update the `SinricPro` library in the future via the Arduino IDE, you will need to reapply this patch to `ChannelController.h`).*

### Code Architecture & How It Works

#### 1. Memory & Radio Link Optimization (`SINRICPRO_NOSSL` + `802.11g`)
- **Heap Savings:** SSL/TLS encryption on the ESP8266 consumes roughly $35\text{ KB}$ of dynamic heap RAM, causing Out-Of-Memory (`OOM`) crashes when parsing long WebSocket payloads. Defining `#define SINRICPRO_NOSSL` before including `SinricPro.h` switches communication to port 80, keeping heap memory free and stable.
- **RF Link Stability:** Setting `WiFi.setPhyMode(WIFI_PHY_MODE_11G)`, `WiFi.setOutputPower(20.5)`, and `WiFi.setSleepMode(WIFI_NONE_SLEEP)` prevents high-rate `802.11n` renegotiation packet drops (`ap_probe_send over`) and eliminates modem sleep latency.

#### 2. Sony SIRC Infrared Protocol (12-bit)
Sony TVs use the **SIRC** (*Sony Infrared Remote Control*) protocol at a $40\text{ kHz}$ carrier frequency with a **12-bit** frame (7 command bits + 5 TV device address bits = `0x01`).
- By manufacturer specification, a Sony TV requires receiving the frame repeated **at least 3 times** spaced by $45\text{ ms}$ to register a button press.
- The `sendSony()` helper calls `IrSender.begin()` before each burst to prevent ESP8266 hardware `Timer1` lockups, yields between pulses, and forces `IR_SEND_PIN` to `LOW` afterward so the IR LED never stays stuck ON.

#### 3. Non-Blocking Queue (`pendingCmd` and `pendingChannel`)
Running long `delay()` calls inside a `SinricPro` callback delays the acknowledgment (`ACK`) packet back to Amazon's servers, causing Alexa to report *"TV is not responding"*.
- Callbacks (`onPowerState`, `onAdjustVolume`, `onChangeChannelNumber`, etc.) **only store the command** in `volatile` variables and return `true` immediately.
- The `loop()` executes `SinricPro.handle()` first so the `ACK` goes out over Wi-Fi, then transmits the queued IR bursts $50\text{ ms}$ later while calling `yield()` between pulses.

#### 4. Anti-Ghost Power Protection (`restoreDeviceStates(false)` + 3 s Window)
On Sony TVs, the power code (`0xA90`) acts as a toggle button. To avoid accidental power toggles when the WebSocket reconnects:
- `SinricPro.restoreDeviceStates(false)` prevents the server from replaying the last stored state upon connection.
- Inside `onPowerState`, any command arriving within **3 seconds** (`millis() - sinricConnectedAt < 3000`) of `SinricPro.onConnected` is safely ignored.

### Setup & Installation
1. Create a free account at [portal.sinric.pro](https://portal.sinric.pro).
2. Go to **Devices** $\rightarrow$ **Add Device**:
   - **Name:** `Tele` (or the name you want to use in Alexa).
   - **Device Type:** `TV`.
3. Go to **Credentials** and copy your `APP_KEY` and `APP_SECRET`.
4. Open the project `.ino` sketch and fill in your credentials (make sure `#define ENABLE_DEBUG` is commented out in production to avoid serial overhead):
   ```cpp
   #define WIFI_SSID     "YOUR_WIFI_SSID"
   #define WIFI_PASS     "YOUR_WIFI_PASSWORD"
   #define APP_KEY       "YOUR_SINRICPRO_APP_KEY"
   #define APP_SECRET    "YOUR_SINRICPRO_APP_SECRET"
   #define TV_ID         "YOUR_TV_DEVICE_ID"
   ```
5. Compile and flash the code to your ESP8266 (`115200` baud).
6. In the **Amazon Alexa** mobile app, enable the **Sinric Pro** skill, sign in, and run device discovery.

### Supported Voice Commands
| Action | Voice Command Example | Sony Hex Code |
| :--- | :--- | :--- |
| **Power ON / OFF (Toggle)** | *"Alexa, turn on TV"* / *"Alexa, turn off TV"* | `0xA90` (Discrete: `0x750` ON / `0xF50` OFF) |
| **Volume Up / Down** | *"Alexa, volume up on TV"* / *"Volume down 5 on TV"* | `0x490` / `0xC90` |
| **Mute / Unmute** | *"Alexa, mute TV"* / *"Alexa, unmute TV"* | `0x290` |
| **Next / Previous Channel** | *"Alexa, next channel on TV"* / *"Channel down on TV"* | `0x090` / `0x890` |
| **Specific Channel** | *"Alexa, change channel to 12 on TV"* | Digits `0-9` (`0x910`–`0x110`) |

### Troubleshooting & Diagnostics
Open the **Serial Monitor** at `115200` baud to check system health every 5 seconds:
```text
[SYS] Vivo | WiFi: 3 | Sinric: 1 | RSSI: -61 dBm
```
- **`WiFi: 3` and `Sinric: 1`:** Optimal and active WebSocket connection.
- **`RSSI` weaker than `-75 dBm` (`-78 dBm` to `-84 dBm`):** Weak Wi-Fi signal causes router disassociations (`ap_probe_send over`) and delays the `ACK` packet beyond Alexa's ~5-second timeout (*"Device is unresponsive"*). Keep `RSSI` stronger than `-70 dBm` by moving the ESP8266 away from the rear metal panel of the TV or closer to your router/access point.
- **Constant reboots with garbled boot characters:** Voltage drop (*brown-out*) during Wi-Fi transmission. Use a dedicated $5\text{ V} / 1\text{ A}$ wall adapter instead of a TV USB port and place a capacitor across `3V3` and `GND`.
- ***"Turn on TV"* does nothing while *"Turn off TV"* works:** Because `0xA90` is a toggle code and Alexa tracks device state in the cloud, turning the TV off with the physical Sony remote leaves Alexa thinking the TV is still `ON`. Say *"Alexa, turn off TV"* once to realign the cloud state (or replace `0xA90` with Sony discrete codes `0x750` for ON and `0xF50` for OFF).

---

## Documentación en Español

Este proyecto convierte un televisor Sony convencional en un dispositivo inteligente controlable por voz mediante **Amazon Alexa** y la plataforma **SinricPro**, utilizando un microcontrolador **ESP8266** (NodeMCU / Wemos D1 Mini) y un diodo emisor infrarrojo (IR) con protocolo **Sony SIRC de 12 bits**.

### Tabla de Contenidos
1. [Características Principales](#características-principales)
2. [Requisitos de Hardware y Conexiones](#requisitos-de-hardware-y-conexiones)
3. [Dependencias de Software](#dependencias-de-software)
4. [Modificación Crítica en la Librería SinricPro (`ChannelController.h`)](#modificación-crítica-en-la-librería-sinricpro-channelcontrollerh)
5. [Arquitectura y Funcionamiento del Código](#arquitectura-y-funcionamiento-del-código)
6. [Configuración e Instalación](#configuración-e-instalación)
7. [Comandos de Voz Soportados](#comandos-de-voz-soportados)
8. [Solución de Problemas y Diagnóstico](#solución-de-problemas-y-diagnóstico)

### Características Principales
- **Control Total por Voz:** Encendido/apagado (`Power`), ajuste relativo y absoluto de volumen (`Volume`), silencio (`Mute`), salto secuencial de canales (`CH+` / `CH-`) y sintonización directa por número de canal (`0-9`).
- **Cola de Ejecución No Bloqueante:** Desacopla la recepción de mensajes WebSocket del envío de pulsos infrarrojos de 40 kHz para que el paquete de confirmación (`ACK`) llegue de inmediato a Amazon, evitando timeouts en Alexa (*"El dispositivo no responde"*).
- **Protección Anti-Reconexión Fantasma:** Desactiva la restauración de estado desde la nube (`SinricPro.restoreDeviceStates(false)`) y aplica una ventana de seguridad de **3 segundos** (`3000 ms`) tras reconectar (`sinricConnectedAt`), evitando que el televisor se encienda o apague solo.
- **Enlace RF y WebSocket Estable en Baja Memoria:** Combina `SINRICPRO_NOSSL` (puerto 80) con modulación fija `802.11g` (`WIFI_PHY_MODE_11G`), `WIFI_NONE_SLEEP` y ping/pong nativo del WebSocket sin reinicios manuales disruptivos.
- **Limpieza Explícita del Pin IR:** Reinicializa `IrSender.begin()` en cada ráfaga y fuerza el pin `IR_SEND_PIN` en `LOW` al finalizar para evitar bloqueos del `Timer1` o consumo continuo del LED infrarrojo.

### Requisitos de Hardware y Conexiones

#### Componentes Necesarios
- **Microcontrolador:** Placa basada en ESP8266 (NodeMCU v2/v3 o Wemos D1 Mini).
- **Emisor Infrarrojo:** 1 LED IR de 940 nm (p. ej., TSAL6200 o reciclado de un control remoto).
- **Transistor Driver (Recomendado):** 1 transistor NPN (2N2222 o BC547) para maximizar el alcance del LED IR.
- **Resistencias:**
  - $R_1 = 1\text{ k}\Omega$ (entre el pin GPIO del ESP8266 y la base del transistor).
  - $R_2 = 100\text{ }\Omega$ (limitadora de corriente para el LED IR).
- **Alimentación y Estabilización:** Fuente dedicada de **$5\text{ V} / 1\text{ A}$** (más 1 capacitor electrolítico opcional de $100\text{ }\mu\text{F}$ a $470\text{ }\mu\text{F}$ entre `3V3` y `GND` para absorber picos de corriente del módem Wi-Fi).

#### Diagrama de Conexión
> **Nota sobre el pin de salida:** La librería `IRremote` utiliza por defecto el pin definido en `PinDefinitionsAndMore.h` (habitualmente **GPIO 4 / D2** en placas NodeMCU/Wemos D1 Mini).

```text
  ESP8266 (NodeMCU)                 Etapa de Potencia IR
  +---------------+
  |           3V3 |o---------------------[ R2: 100 Ω ]-----|>|----- (Colector 2N2222)
  |               |                                      LED IR
  |    GPIO 4 (D2)|o-----[ R1: 1 kΩ ]--------------------(Base 2N2222)
  |               |
  |           GND |o-------------------------------------(Emisor 2N2222)
  +---------------+
```

#### Tabla de Pines
| Pin ESP8266 | Función | Conexión |
| :--- | :--- | :--- |
| **3V3 / VIN** | Alimentación positiva | Ánodo (+) del LED IR a través de resistencia de $100\text{ }\Omega$ |
| **GPIO 4 (D2)** | Señal modulada IR (40 kHz) | Base del transistor NPN a través de resistencia de $1\text{ k}\Omega$ |
| **GND** | Tierra común | Emisor del transistor NPN y negativo de fuente |

*Consejo de montaje y señal:* El chasis metálico trasero de los televisores atenúa fuertemente la señal Wi-Fi de 2.4 GHz. Ubica el ESP8266 separado al menos 20–30 cm del televisor (o más cerca del router/punto de acceso) y extiende únicamente los dos cables hacia el LED infrarrojo; soporta hasta 1.5 metros sin pérdida de señal.

### Dependencias de Software
Instala las siguientes librerías desde el Gestor de Librerías del IDE de Arduino:
1. **ESP8266 Board Package** (v3.1.2 o superior).
2. **SinricPro** (v5.1.1 o superior) + sus dependencias (`WebSockets` y `ArduinoJson`).
3. **IRremote** by Armin Joachimsmeyer (v4.x).

### Modificación Crítica en la Librería SinricPro (`ChannelController.h`)

#### ¿Por qué fue necesario modificar la librería original?
Cuando le pides a Alexa *"Pon el canal 5 en la Tele"*, la Skill de Alexa envía un payload JSON a SinricPro donde el número de canal llega como un **entero JSON** (`"channel": 5` o dentro del objeto `channelMetadata`) en lugar de una cadena de texto (`"5"`).

En la versión estándar de `SinricPro`, el controlador `ChannelController.h` evalúa únicamente si el campo es de tipo `const char*` / `String` (`.is<const char*>()`). Al recibir un tipo numérico entero, la validación original falla silenciosamente y **nunca invoca** el callback `onChangeChannelNumber` ni `onChangeChannel`.

#### ¿Qué se modificó exactamente?
1. Localiza la carpeta de librerías de Arduino en tu sistema:
   - **Windows:** `Documentos\Arduino\libraries\SinricPro\src\Capabilities\ChannelController.h`
   - **macOS / Linux:** `~/Arduino/libraries/SinricPro/src/Capabilities/ChannelController.h`
2. Dentro del manejador de `changeChannel` en `ChannelController.h`, se añadió soporte para evaluar y extraer valores enteros (`.is<int>()` / `.as<int>()`) cuando el JSON recibido no es una cadena de texto, redirigiéndolo correctamente al callback `changeChannelNumberCallback`:

```cpp
// Ejemplo conceptual de la validación agregada en ChannelController.h:
if (request["value"]["channel"].containsKey("number")) {
  if (request["value"]["channel"]["number"].is<int>()) {
    int channelNumber = request["value"]["channel"]["number"].as<int>();
    if (changeChannelNumberCallback) {
      success = changeChannelNumberCallback(deviceId, channelNumber, channelName);
    }
  } else if (request["value"]["channel"]["number"].is<const char*>()) {
    // Manejo original por cadena de texto
    ...
  }
}
```
*(Nota: Si actualizas la librería `SinricPro` en el futuro desde el IDE de Arduino, deberás reaplicar este parche en `ChannelController.h`).*

### Arquitectura y Funcionamiento del Código

#### 1. Optimización de Memoria y Enlace de Radio (`SINRICPRO_NOSSL` + `802.11g`)
- **Ahorro de RAM:** El cifrado SSL/TLS en el ESP8266 consume aproximadamente $35\text{ KB}$ de memoria RAM dinámica (Heap), provocando reinicios por falta de memoria (`OOM`) al procesar paquetes WebSocket largos. Al definir `#define SINRICPRO_NOSSL` antes de incluir `SinricPro.h`, la comunicación opera por el puerto 80, manteniendo la RAM libre y estable.
- **Estabilidad RF:** Configurar `WiFi.setPhyMode(WIFI_PHY_MODE_11G)`, `WiFi.setOutputPower(20.5)` y `WiFi.setSleepMode(WIFI_NONE_SLEEP)` evita pérdidas de tramas al renegociar velocidades altas `802.11n` (`ap_probe_send over`) y elimina latencias por ahorro de energía del módem.

#### 2. Protocolo Infrarrojo Sony SIRC (12 bits)
Los televisores Sony utilizan el protocolo **SIRC** (*Sony Infrared Remote Control*) con portadora de $40\text{ kHz}$ y trama de **12 bits** (7 bits de comando + 5 bits de dirección de dispositivo TV = `0x01`).
- Por especificación del fabricante, un televisor Sony requiere recibir la trama repetida **mínimo 3 veces** con una separación de $45\text{ ms}$ para validar una pulsación.
- La función `sendSony()` reinicializa `IrSender.begin()` antes de cada ráfaga para evitar bloqueos del `Timer1` de hardware del ESP8266, cede tiempo con `yield()` entre pulsos y fuerza `IR_SEND_PIN` en `LOW` al finalizar para que el LED nunca quede encendido.

#### 3. Cola No Bloqueante (`pendingCmd` y `pendingChannel`)
Ejecutar `delay()` largos dentro de un callback de `SinricPro` retrasa el paquete de confirmación (`ACK`) hacia los servidores de Amazon, provocando que Alexa reporte *"Tele no responde"*.
- Los callbacks (`onPowerState`, `onAdjustVolume`, `onChangeChannelNumber`, etc.) **solo guardan la orden** en variables `volatile` y retornan `true` inmediatamente.
- El `loop()` ejecuta `SinricPro.handle()` primero para despachar el `ACK` por Wi-Fi, y $50\text{ ms}$ después transmite las ráfagas IR llamando a `yield()` entre pulsos.

#### 4. Protección Anti-Encendido Automático (`restoreDeviceStates(false)` + Ventana de 3 s)
En televisores Sony, el código `0xA90` actúa como botón de alternancia (*toggle*). Para evitar encendidos o apagados accidentales al reconectar el WebSocket:
- `SinricPro.restoreDeviceStates(false)` impide que el servidor reenvíe el último estado guardado al establecer conexión.
- Dentro de `onPowerState`, cualquier comando recibido durante los primeros **3 segundos** (`millis() - sinricConnectedAt < 3000`) tras `SinricPro.onConnected` se ignora de forma segura.

### Configuración e Instalación
1. Crea una cuenta gratuita en [portal.sinric.pro](https://portal.sinric.pro).
2. Ve a **Dispositivos** $\rightarrow$ **Añadir dispositivo**:
   - **Nombre:** `Tele` (o el nombre con el que deseas llamarlo en Alexa).
   - **Tipo de dispositivo:** `TV`.
3. Ve a **Credenciales** y copia tu `APP_KEY` y `APP_SECRET`.
4. Abre el archivo `.ino` del proyecto y rellena tus datos (asegúrate de dejar `#define ENABLE_DEBUG` comentado en producción para evitar sobrecarga serial):
   ```cpp
   #define WIFI_SSID     "TU_RED_WIFI"
   #define WIFI_PASS     "TU_CONTRASEÑA_WIFI"
   #define APP_KEY       "TU_APP_KEY_DE_SINRICPRO"
   #define APP_SECRET    "TU_APP_SECRET_DE_SINRICPRO"
   #define TV_ID         "EL_ID_DE_TU_DISPOSITIVO_TV"
   ```
5. Compila y sube el código a tu ESP8266 (`115200` baudios).
6. En la app móvil de **Amazon Alexa**, activa la skill **Sinric Pro**, inicia sesión y ejecuta la detección de dispositivos.

### Comandos de Voz Soportados
| Acción | Ejemplo de Comando de Voz | Código Hex Sony |
| :--- | :--- | :--- |
| **Encender / Apagar (Toggle)** | *"Alexa, enciende la Tele"* / *"Alexa, apaga la Tele"* | `0xA90` (Discretos: `0x750` ON / `0xF50` OFF) |
| **Subir / Bajar Volumen** | *"Alexa, sube el volumen en la Tele"* / *"Baja el volumen 5 puntos"* | `0x490` / `0xC90` |
| **Silenciar** | *"Alexa, silencia la Tele"* / *"Quita el silencio de la Tele"* | `0x290` |
| **Siguiente / Anterior Canal** | *"Alexa, siguiente canal en la Tele"* / *"Canal anterior"* | `0x090` / `0x890` |
| **Canal Específico** | *"Alexa, cambia al canal 12 en la Tele"* | Dígitos `0-9` (`0x910`–`0x110`) |

### Solución de Problemas y Diagnóstico
Abre el **Monitor Serie** a `115200` baudios para supervisar el estado del sistema cada 5 segundos:
```text
[SYS] Vivo | WiFi: 3 | Sinric: 1 | RSSI: -61 dBm
```
- **`WiFi: 3` y `Sinric: 1`:** Conexión WebSocket óptima y operativa.
- **`RSSI` inferior a `-75 dBm` (`-78 dBm` a `-84 dBm`):** Una señal Wi-Fi débil provoca desasociaciones del router (`ap_probe_send over`) y retrasa el envío del `ACK` más allá del límite de espera de ~5 segundos de Alexa (*"Tele no responde"*). Mantén el `RSSI` por encima de `-70 dBm` alejando el ESP8266 del chasis metálico trasero del televisor o acercándolo al router/punto de acceso.
- **Reinicios constantes con caracteres ilegibles en el arranque:** Caída de voltaje (*brown-out*) al transmitir Wi-Fi. Utiliza un cargador dedicado de $5\text{ V} / 1\text{ A}$ en lugar de un puerto USB del televisor y añade un capacitor entre `3V3` y `GND`.
- ***"Prende la tele"* no actúa mientras *"apaga la tele"* sí funciona:** Como `0xA90` es un código *toggle* y Alexa guarda el estado en la nube, si apagaste el televisor con el control físico de Sony, Alexa seguirá registrándolo como encendido (`ON`). Di *"Alexa, apaga la tele"* una vez para realinear el estado (o sustituye `0xA90` por los códigos discretos de Sony `0x750` para encendido y `0xF50` para apagado).