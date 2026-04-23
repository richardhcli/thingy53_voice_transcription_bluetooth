import asyncio
import wave
import time
import logging
import whisper
from bleak import BleakClient, BleakScanner

# ============================================================================
# CONFIGURATION & LOGGING SETUP
# ============================================================================
logging.basicConfig(
    level=logging.INFO,
    format="%(asctime)s [%(levelname)s] %(message)s",
    datefmt="%H:%M:%S"
)

NUS_TX_UUID = "6e400003-b5a3-f393-e0a9-e50e24dcca9e"

SAMPLE_RATE = 16000
RECORD_SECONDS = 10
CHANNELS = 1
SAMPLE_WIDTH = 2 

audio_data = bytearray()
packet_count = 0
total_bytes = 0

# ============================================================================
# BLUETOOTH CALLBACK
# ============================================================================
def rx_handler(sender, data):
    global audio_data, packet_count, total_bytes
    audio_data.extend(data)
    packet_count += 1
    total_bytes += len(data)

# ============================================================================
# MAIN ASYNC ROUTINE
# ============================================================================
async def main():
    global audio_data, packet_count, total_bytes
    
    logging.info("Loading AI Transcription Model (Whisper Base)...")
    model = whisper.load_model("base")

    logging.info("Scanning for 'Thingy53_Audio'...")
    devices = await BleakScanner.discover()
    thingy_address = None
    
    for d in devices:
        if d.name == "Thingy53_Audio":
            thingy_address = d.address
            break
            
    if not thingy_address:
        logging.error("Device not found. Ensure it is powered on and advertising.")
        return

    logging.info(f"Found Device! Connecting to {thingy_address}...")
    
    # ------------------------------------------------------------------------
    # THE ROBUST CONNECTION WRAPPER
    # ------------------------------------------------------------------------
    max_retries = 3
    connection_successful = False
    
    for attempt in range(max_retries):
        try:
            async with BleakClient(thingy_address) as client:
                # 1. THE WINDOWS STABILIZER
                logging.info("Connected! Waiting 1.5s for Windows to finalize MTU/PHY negotiation...")
                await asyncio.sleep(1.5) 
                
                # 2. THE SUBSCRIPTION
                logging.info("Subscribing to audio stream (Flipping the Thingy:53 valve)...")
                await client.start_notify(NUS_TX_UUID, rx_handler)
                
                # 3. THE HEARTBEAT LOOP
                logging.info(f"--- RECORDING FOR {RECORD_SECONDS} SECONDS ---")
                for i in range(RECORD_SECONDS):
                    await asyncio.sleep(1)
                    kb_received = total_bytes / 1024
                    logging.info(f"Recording [{i+1}/{RECORD_SECONDS}s] | Received: {packet_count} packets ({kb_received:.2f} KB)")
                
                logging.info("--- RECORDING COMPLETE ---")
                
                # 4. GRACEFUL DISCONNECT
                await client.stop_notify(NUS_TX_UUID)
                logging.info("Unsubscribed from stream. Disconnecting gracefully...")
                
                connection_successful = True
                break # Break out of the retry loop upon success
                
        except Exception as e:
            logging.error(f"Bluetooth connection failed on attempt {attempt + 1}: {e}")
            if attempt < max_retries - 1:
                logging.info("Retrying in 2 seconds...")
                await asyncio.sleep(2)
            else:
                logging.error("Maximum retries reached. Aborting.")
                return

    # ============================================================================
    # POST-PROCESSING & TRANSCRIPTION
    # ============================================================================
    if not connection_successful or total_bytes == 0:
        logging.error("CRITICAL FAILURE: No audio data was received.")
        return

    wav_filename = "output.wav"
    logging.info(f"Saving {total_bytes} bytes to {wav_filename}...")
    with wave.open(wav_filename, 'wb') as wf:
        wf.setnchannels(CHANNELS)
        wf.setsampwidth(SAMPLE_WIDTH)
        wf.setframerate(SAMPLE_RATE)
        wf.writeframes(audio_data)

    logging.info("Processing audio through Whisper AI...")
    start_time = time.time()
    
    result = model.transcribe(wav_filename, fp16=False)
    
    transcribe_time = time.time() - start_time
    
    print("\n" + "="*60)
    print("🎤 TRANSCRIPTION RESULT:")
    print(f'"{result["text"].strip()}"')
    print("="*60)
    logging.info(f"Transcription completed in {transcribe_time:.2f} seconds.")

if __name__ == "__main__":
    asyncio.run(main())