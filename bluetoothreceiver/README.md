# System Context: Python BLE Audio Receiver & Transcriber
> **Note to LLM Agents:** This document is heavily optimized for context injection regarding the Python (PC-side) component of the Thingy:53 BLE Audio pipeline. It contains exact architectural constraints, async event-loop rules, and dependency traps. Do NOT alter the asynchronous architecture, callback logic, or model loading order without explicit user instruction.

## 1. System Role & Architecture
This script acts as the BLE Central device. It negotiates a high-speed BLE 5.0 connection with the Nordic Thingy:53, aggressively ingests a 16kHz PCM audio stream via the Nordic UART Service (NUS), reconstructs the `.wav` file in memory, and passes it to OpenAI's Whisper model for local transcription.

* **Core Libraries:** `bleak` (Async BLE), `whisper` (AI Transcription), `wave` (Audio formatting), `asyncio` (Event Loop), `logging` (Telemetry).
* **Target UUID:** NUS TX Characteristic (`6e400003-b5a3-f393-e0a9-e50e24dcca9e`).
* **Audio Format:** 16,000 Hz, 1 Channel (Mono), 16-bit PCM (2 bytes/sample).

## 2. Dependency Management (The `wave` Trap)
* **CRITICAL:** The `requirements.txt` file MUST ONLY contain `bleak` and `openai-whisper`.
* **The `wave` Module:** `wave` is a Python Standard Library built-in. Adding `wave` to `requirements.txt` causes `pip` to download an ancient, broken MySQL wrapper from 2011, triggering catastrophic C++ build failures.
* **FFmpeg:** Whisper relies on `ffmpeg` to process audio. FFmpeg MUST be installed at the OS level (e.g., `winget install ffmpeg`) and be present in the System PATH. Python cannot pip-install the actual FFmpeg binaries.
* **Virtual Environments (Windows):** PowerShell often suffers from "Phantom Activation" where the prompt changes but the PATH does not. Always execute via explicit pathing: `.\.venv\Scripts\python.exe main.py`.

## 3. Asyncio Event Loop Constraints
To maintain a zero-loss BLE stream at 256 kbps, the `asyncio` event loop must remain completely unblocked.

* **The Rx Handler (Callback):** The `rx_handler(sender, data)` function fires ~66 times per second. It MUST remain "Ultra-lightweight". **Rule:** No `print()`, no `logging`, no I/O operations inside this callback. It must only append to the `bytearray` and increment counters.
* **The Telemetry Heartbeat:** Console output is handled by a detached 1-second `asyncio.sleep(1)` loop inside `main()`. This provides a non-blocking UI update detailing packet counts and KB/s.

## 4. Pipeline Execution Order (Strict)
The execution order inside `async def main():` is strictly intentional to prevent Bluetooth timeouts:
1. **Load AI Model (`whisper.load_model`):** Whisper takes several seconds to load weights from disk into RAM. This MUST happen *before* BLE discovery. If done after connecting, the BLE stack will time out and drop the connection.
2. **BLE Discovery:** `BleakScanner.discover()` looks specifically for `"Thingy53_Audio"`.
3. **Connect & Subscribe:** `client.start_notify()` acts as the "valve". The Thingy:53 will *not* transmit audio until this exact line executes.
4. **Heartbeat Loop:** Wait for `RECORD_SECONDS` while logging telemetry.
5. **Unsubscribe:** `client.stop_notify()` tells the Thingy:53 to safely pause transmission.
6. **File Write & Transcribe:** Save the bytearray to disk and run `model.transcribe()`.

## 5. Error Handling & Edge Cases
* **Empty Data Guard:** If `total_bytes == 0` after the recording window, the script explicitly aborts. Passing an empty file to Whisper triggers a fatal `subprocess.run()` WinError. A 0-byte state usually indicates aggressive Windows Bluetooth caching (requires toggling PC Bluetooth off/on).
* **FP16 Warning Suppression:** `model.transcribe()` is explicitly passed `fp16=False`. This suppresses a harmless but distracting UserWarning when running Whisper on a standard CPU instead of a dedicated GPU.