## 1. System Architecture Overview
A real-time, zero-loss audio streaming pipeline from a Nordic Thingy:53 to a Windows PC, culminating in AI-driven speech-to-text.

* **Edge Hardware:** Nordic Thingy:53 (nRF5340 Dual-Core SoC).
* **Audio Source:** Hardware DMIC (PDM) capturing 16kHz, 16-bit PCM.
* **Transport Layer:** Bluetooth Low Energy (BLE) 5.0 High Speed (2M PHY) via Nordic UART Service (NUS) using Data Length Extension (DLE) for 251-byte MTUs.
* **PC Receiver:** Python `bleak` async client on Windows.
* **AI Backend:** OpenAI Whisper (Base model) via FFmpeg.

## 2. Directory & File Structure
```text
project_root/
├── app.overlay                      # Maps pdm0 pins to Thingy:53 hardware
├── prj.conf                         # Application Core (cpuapp) Zephyr config
├── child_image/
│   └── hci_ipc.conf                 # Network Core (cpunet) Zephyr config (CRITICAL)
├── src/
│   └── main.cpp                     # Zephyr RTOS C++ Application
└── python_client/
    ├── requirements.txt             # bleak, openai-whisper (NO built-in modules)
    └── main.py                      # Async BLE receiver & Whisper pipeline
3. Core Subsystems & Hard Constraints
A. The Audio/BLE Bridge (C++ Firmware)
1-to-1 Packet Mapping: The DMIC is hardware-configured to interrupt exactly every 240 bytes. 1 Microphone Block = 1 BLE MTU Payload.

Deep Memory Buffering: rx_mem_slab uses BLOCK_COUNT = 64 (up from 16) to act as a 1-second deep shock absorber during BLE connection jitters.

The "Valve" Logic: The C++ main loop ONLY passes data to bt_nus_send if pc_is_listening == true. This flag is explicitly managed by the nus_send_enabled_cb callback. Do not use k_msleep() to wait for PC negotiation; rely on the callback state.

B. The Anti-Crash Logging Architecture
Constraint: Never use printf in the fast loop. UART transmission blocks the CPU, starving the Bluetooth stack and causing immediate disconnects.

Constraint: The C++ code uses Zephyr's Deferred Logging subsystem (LOG_INF, LOG_DBG).

The Silent Filter: bt_nus_send will occasionally fail during aggressive transmission. The loop explicitly and silently ignores -ENOMEM (TX queue full), -EINVAL (PC not fully subscribed), and -EMSGSIZE (MTU not yet expanded). Logging these expected errors causes a "Logging Cascade Failure," draining the memory pool and causing a No room in RX queue hardware crash.

C. nRF5340 Dual-Core Kconfig Separation
Application Core (prj.conf): Contains CONFIG_BT_NUS, CONFIG_AUDIO, CONFIG_LOG.

Network Core (child_image/hci_ipc.conf): Contains CONFIG_BT_CTLR_DATA_LENGTH_MAX=251 and CONFIG_BT_CTLR_TX_BUFFERS=10.

Historical Context: Placing CONFIG_BT_CTLR_* variables in prj.conf on a dual-core chip causes pristine build Kconfig rejections.

D. The Python Receiver (PC)
Async Telemetry: Python uses logging for a 1-second interval heartbeat. Do NOT use print() inside the rx_handler callback; printing 60+ times a second causes the Python asyncio event loop to stutter and drop BLE packets.

Pre-loading AI: whisper.load_model("base") is executed before BLE discovery to prevent Bluetooth timeouts during local disk I/O.

Zero-Byte Guard: Script explicitly checks for total_bytes == 0 before passing to Whisper to prevent obscure FFmpeg subprocess tracebacks.

Windows Dependencies: Requires FFmpeg installed at the OS level (e.g., via winget) and virtual environment explicitly invoked (.\.venv\Scripts\python.exe -m pip) to bypass PowerShell Path phantom activation bugs.

4. Known Error Codes & Meanings
If modifying this codebase, refer to this explicit error mapping:

TX Error -22 (-EINVAL): Thingy:53 tried to send a BLE notification before Windows explicitly sent the CCCD write request to subscribe.

TX Error -90 (-EMSGSIZE): Thingy:53 tried to send 240 bytes before Windows successfully expanded the BLE MTU size.

TX Error -12 (-ENOMEM): Zephyr's BT_CTLR_TX_BUFFERS are temporarily saturated.

Zephyr Disconnect Reason 19: BT_HCI_ERR_REM_USER_CONN_TERM. Normal graceful disconnect triggered by Python's stop_notify.

Python [WinError 2] in Subprocess: FFmpeg is missing from the Windows System PATH.
"""