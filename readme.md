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
* **Full Voice Control:** Power ON/OFF (`Power`), relative and absolute volume adjustment (`Volume`), mute toggle (`Mute`), sequential channel skipping (`CH+` / `CH-`), and direct numeric channel tuning (`0-9`).
* **Non-Blocking Execution Queue:** Decouples incoming WebSocket messages from 40 kHz IR pulse transmission to prevent Alexa timeout errors (*"Device is unresponsive"*).
* **Anti-Ghost Reconnection Protection:** State-flag lock (`allowPowerCommands`) that ignores initial synchronization packets after network drops or socket restarts, preventing the TV from turning on or off by itself.
* **Socket Watchdog & NAT Keep-Alive:** Monitors the real state of the WebSocket tunnel against router NAT timeouts and keeps the connection alive in low-memory mode (`SINRICPRO_NOSSL`).
* **Clean IR Timer Reinitialization:** Prevents hardware `Timer1` lockups on the ESP8266 after sending multiple IR bursts.

### Hardware Requirements & Wiring

#### Components Needed
* **Microcontroller:** ESP8266-based board (NodeMCU v2/v3 or Wemos D1 Mini).
* **Infrared Emitter:** 1x 940 nm IR LED (e.g., TSAL6200 or salvaged from an old remote).
* **Driver Transistor (Recommended):** 1x NPN transistor (2N2222 or BC547) to maximize IR transmission range.
* **Resistors:**
  * $R_1 = 1\text{ k}\Omega$ (between the ESP8266 GPIO pin and the transistor base).
  * $R_2 = 100\text{ }\Omega$ (current-limiting resistor for the IR LED).
* **Power Stabilization (Optional/Recommended):** 1x electrolytic capacitor ($100\text{ }\mu\text{F}$ to $470\text{ }\mu\text{F}$) across `3V3` and `GND` to absorb Wi-Fi modem current spikes.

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

*Mounting tip:* If your TV has a rear metal shielding plate that attenuates the Wi-Fi signal, place the ESP8266 away from the TV chassis and extend only the two wires going to the IR LED (it works reliably with wires up to 1.5 meters long without signal loss).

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
   * **Windows:** `Documents\Arduino\libraries\SinricPro\src\Capabilities\ChannelController.h`
   * **macOS / Linux:** `~/Arduino/libraries/SinricPro/src/Capabilities/ChannelController.h`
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

#### 1. Memory & Network Optimization (`#define SINRICPRO_NOSSL`)
SSL/TLS encryption on the ESP8266 consumes roughly $35\text{ KB}$ of dynamic heap RAM, causing Out-Of-Memory (`OOM`) crashes when parsing long WebSocket payloads. Defining `SINRICPRO_NOSSL` before including `SinricPro.h` switches communication to port 80 without heavy encryption, keeping heap memory free and stable.

#### 2. Sony SIRC Infrared Protocol (12-bit)
Sony TVs use the **SIRC** (*Sony Infrared Remote Control*) protocol at a $40\text{ kHz}$ carrier frequency with a **12-bit** frame (7 command bits + 5 TV device address bits = `0x01`).
* By manufacturer specification, a Sony TV requires receiving the frame repeated **at least 3 times** spaced by $45\text{ ms}$ to register a button press.
* The `sendSony()` helper calls `IrSender.begin()` before each burst to prevent ESP8266 hardware `Timer1` lockups and forces the output pin `LOW` afterward so the IR LED never stays stuck ON.

#### 3. Non-Blocking Queue (`pendingCmd` and `pendingChannel`)
Running long `delay()` calls inside a `SinricPro` callback prevents the microcontroller from returning the acknowledgment (`ACK`) packet to Amazon's servers, causing Alexa to report *"TV is not responding"*.
* Callbacks (`onPowerState`, `onAdjustVolume`, `onChangeChannelNumber`, etc.) **only store the command** in `volatile` variables and return `true` immediately.
* The `loop()` picks up the queued command $60\text{ ms}$ later (after the `ACK` has been sent over Wi-Fi) and transmits the IR bursts while calling `yield()` between pulses to keep the TCP/IP stack responsive.

#### 4. Anti-Auto-Power-On Lock (`allowPowerCommands`)
On Sony TVs, the power code (`0xA90`) acts as a toggle button. When the ESP8266 reconnects after a network drop, the server may send an initial state sync packet that would accidentally turn the TV on or off.
* The `allowPowerCommands` flag stays `false` throughout any disconnection and is only enabled **4 seconds** (`4000 ms`) after `SinricPro.onConnected` fires.

#### 5. Socket Watchdog & NAT Keep-Alive
* **Keep-Alive (every 30 s):** Sends `myTV.sendMuteEvent(false)` periodically to prevent the home router from closing the TCP port due to NAT inactivity.
* **Watchdog (35 s):** If `WiFi.status() == WL_CONNECTED` while `SinricPro.isConnected()` remains `false` for over 35 seconds, it calls `SinricPro.stop()` and `SinricPro.begin()` to automatically re-establish the WebSocket tunnel.

### Setup & Installation
1. Create a free account at [portal.sinric.pro](https://portal.sinric.pro).
2. Go to **Devices** $\rightarrow$ **Add Device**:
   * **Name:** `Tele` (or the name you want to use in Alexa).
   * **Device Type:** `TV`.
3. Go to **Credentials** and copy your `APP_KEY` and `APP_SECRET`.
4. Open the project `.ino` sketch and fill in your credentials:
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
| **Power ON / OFF** | *"Alexa, turn on TV"* / *"Alexa, turn off TV"* | `0xA90` |
| **Volume Up / Down** | *"Alexa, volume up on TV"* / *"Volume down 5 on TV"* | `0x490` / `0xC90` |
| **Mute / Unmute** | *"Alexa, mute TV"* / *"Alexa, unmute TV"* | `0x290` |
| **Next / Previous Channel** | *"Alexa, next channel on TV"* / *"Channel down on TV"* | `0x090` / `0x890` |
| **Specific Channel** | *"Alexa, change channel to 12 on TV"* | Digits `0-9` (`0x910`–`0x110`) |

### Troubleshooting & Diagnostics
Open the **Serial Monitor** at `115200` baud to check system health every 5 seconds:
```text
[SYS] Vivo | WiFi: 3 | Sinric: 1 | RSSI: -68 dBm
```
* **`WiFi: 3` and `Sinric: 1`:** Optimal and active connection.
* **`RSSI` weaker than `-78 dBm` (`-80 dBm` or lower):** Very weak Wi-Fi signal. Move the ESP8266 away from the rear metal panel of the TV or closer to the router/repeater to prevent WebSocket drops.
* **Constant reboots with garbled boot characters:** Voltage drop (*brown-out*) during Wi-Fi transmission. Use a dedicated $5\text{ V} / 1\text{ A}$ wall adapter instead of the TV's USB port and place a capacitor across `3V3` and `GND`.
* **Alexa says *"TV is not responding"* even though `Sinric: 1`:** Check `portal.sinric.pro/dashboard` to verify the device card has a green top bar. If it persists, delete duplicate devices in the Alexa app, disable the **Sinric Pro** skill, and relink your account.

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
* **Control Total por Voz:** Encendido/apagado (`Power`), ajuste relativo y absoluto de volumen (`Volume`), silencio (`Mute`), salto secuencial de canales (`CH+` / `CH-`) y sintonización directa por número de canal (`0-9`).
* **Cola de Ejecución No Bloqueante:** Desacopla la recepción de mensajes WebSocket del envío de pulsos infrarrojos de 40 kHz para evitar timeouts en Alexa (*"El dispositivo no responde"*).
* **Protección Anti-Reconexión Fantasma:** Bloqueo temporal por bandera de estado (`allowPowerCommands`) que ignora paquetes de sincronización inicial tras cortes de red o reinicios del socket, evitando que el televisor se encienda o apague solo.
* **Vigilante de Socket (Watchdog) y Keep-Alive:** Supervisa el estado real del túnel WebSocket frente a cierres NAT del router y mantiene la conexión activa en entornos de baja memoria (`SINRICPRO_NOSSL`).
* **Reinicialización Limpia del Timer IR:** Evita bloqueos del `Timer1` por hardware en el ESP8266 tras múltiples ráfagas infrarrojas.

### Requisitos de Hardware y Conexiones

#### Componentes Necesarios
* **Microcontrolador:** Placa basada en ESP8266 (NodeMCU v2/v3 o Wemos D1 Mini).
* **Emisor Infrarrojo:** 1 LED IR de 940 nm (p. ej., TSAL6200 o reciclado de un control remoto).
* **Transistor Driver (Recomendado):** 1 transistor NPN (2N2222 o BC547) para maximizar el alcance del LED IR.
* **Resistencias:**
  * $R_1 = 1\text{ k}\Omega$ (entre el pin GPIO del ESP8266 y la base del transistor).
  * $R_2 = 100\text{ }\Omega$ (limitadora de corriente para el LED IR).
* **Estabilización de Energía (Opcional/Recomendado):** 1 capacitor electrolítico de $100\text{ }\mu\text{F}$ a $470\text{ }\mu\text{F}$ entre `3V3` y `GND` para absorber picos de corriente del módem Wi-Fi.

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

*Consejo de montaje:* Si el televisor tiene chasis metálico trasero que atenúa la señal Wi-Fi, ubica el ESP8266 separado del televisor y extiende únicamente los dos cables hacia el LED infrarrojo (soporta hasta 1.5 metros sin pérdida de señal).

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
   * **Windows:** `Documentos\Arduino\libraries\SinricPro\src\Capabilities\ChannelController.h`
   * **macOS / Linux:** `~/Arduino/libraries/SinricPro/src/Capabilities/ChannelController.h`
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

#### 1. Optimización de Memoria y Red (`#define SINRICPRO_NOSSL`)
El cifrado SSL/TLS en el ESP8266 consume aproximadamente $35\text{ KB}$ de memoria RAM dinámica (Heap), lo que provoca reinicios por falta de memoria (`OOM`) al procesar paquetes WebSocket largos. Al definir `SINRICPRO_NOSSL` antes de incluir `SinricPro.h`, la comunicación opera por el puerto 80 sin cifrado pesado, manteniendo la RAM libre y estable.

#### 2. Protocolo Infrarrojo Sony SIRC (12 bits)
Los televisores Sony utilizan el protocolo **SIRC** (*Sony Infrared Remote Control*) con portadora de $40\text{ kHz}$ y trama de **12 bits** (7 bits de comando + 5 bits de dirección de dispositivo TV = `0x01`).
* Por especificación del fabricante, un televisor Sony requiere recibir la trama repetida **mínimo 3 veces** con una separación de $45\text{ ms}$ para validar una pulsación.
* La función `sendSony()` reinicializa `IrSender.begin()` antes de cada ráfaga para evitar bloqueos del `Timer1` de hardware del ESP8266 y fuerza el pin en `LOW` al finalizar para evitar que el LED quede encendido.

#### 3. Cola No Bloqueante (`pendingCmd` y `pendingChannel`)
Ejecutar `delay()` largos dentro de un callback de `SinricPro` impide que el microcontrolador envíe el paquete de confirmación (`ACK`) a los servidores de Amazon, provocando que Alexa reporte *"Tele no responde"*.
* Los callbacks (`onPowerState`, `onAdjustVolume`, `onChangeChannelNumber`, etc.) **solo guardan la orden** en variables `volatile` y retornan `true` inmediatamente.
* El `loop()` detecta la orden pendiente $60\text{ ms}$ después (cuando el `ACK` ya salió por Wi-Fi) y ejecuta las ráfagas IR llamando a `yield()` entre pulsos para no detener la pila TCP/IP.

#### 4. Bloqueo Anti-Encendido Automático (`allowPowerCommands`)
En televisores Sony, el código de encendido y apagado (`0xA90`) funciona como un botón de alternancia (*toggle*). Cuando el ESP8266 se reconecta tras un corte de internet, el servidor puede enviar un paquete de sincronización inicial que encendería o apagaría el televisor solo.
* La bandera `allowPowerCommands` permanece en `false` durante toda la desconexión y solo se habilita **4 segundos después** (`4000 ms`) de haber recibido el evento `SinricPro.onConnected`.

#### 5. Watchdog de Socket y Keep-Alive NAT
* **Keep-Alive (cada 30 s):** Envía `myTV.sendMuteEvent(false)` periódicamente para evitar que el router doméstico cierre el puerto TCP por inactividad NAT.
* **Watchdog (35 s):** Si `WiFi.status() == WL_CONNECTED` pero `SinricPro.isConnected()` permanece en `false` por más de 35 segundos, ejecuta `SinricPro.stop()` y `SinricPro.begin()` para restablecer el WebSocket automáticamente.

### Configuración e Instalación
1. Crea una cuenta gratuita en [portal.sinric.pro](https://portal.sinric.pro).
2. Ve a **Dispositivos** $\rightarrow$ **Añadir dispositivo**:
   * **Nombre:** `Tele` (o el nombre con el que deseas llamarlo en Alexa).
   * **Tipo de dispositivo:** `TV`.
3. Ve a **Credenciales** y copia tu `APP_KEY` y `APP_SECRET`.
4. Abre el archivo `.ino` del proyecto y rellena tus datos:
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
| **Encender / Apagar** | *"Alexa, enciende la Tele"* / *"Alexa, apaga la Tele"* | `0xA90` |
| **Subir / Bajar Volumen** | *"Alexa, sube el volumen en la Tele"* / *"Baja el volumen 5 puntos"* | `0x490` / `0xC90` |
| **Silenciar** | *"Alexa, silencia la Tele"* / *"Quita el silencio de la Tele"* | `0x290` |
| **Siguiente / Anterior Canal** | *"Alexa, siguiente canal en la Tele"* / *"Canal anterior"* | `0x090` / `0x890` |
| **Canal Específico** | *"Alexa, cambia al canal 12 en la Tele"* | Dígitos `0-9` (`0x910`–`0x110`) |

### Solución de Problemas y Diagnóstico
Abre el **Monitor Serie** a `115200` baudios para supervisar el estado del sistema cada 5 segundos:
```text
[SYS] Vivo | WiFi: 3 | Sinric: 1 | RSSI: -68 dBm
```
* **`WiFi: 3` y `Sinric: 1`:** Conexión óptima y operativa.
* **`RSSI` inferior a `-78 dBm` (`-80 dBm` o peor):** Señal Wi-Fi muy débil. Aleja el ESP8266 de la parte trasera metálica del televisor o acércalo al router/repetidor para evitar micro-cortes en el WebSocket.
* **Reinicios constantes con caracteres ilegibles en el arranque:** Caída de voltaje (*brown-out*) al transmitir Wi-Fi. Utiliza un cargador dedicado de $5\text{ V} / 1\text{ A}$ en lugar del puerto USB del televisor y añade un capacitor entre `3V3` y `GND`.
* **Alexa dice *"Tele no responde"* aunque `Sinric: 1`:** Verifica en `portal.sinric.pro/dashboard` que la tarjeta del dispositivo tenga la franja superior verde. Si sigue fallando, elimina los dispositivos duplicados en la app de Alexa, desactiva la skill **Sinric Pro** y vuelve a vincularla.