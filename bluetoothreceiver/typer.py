import time
import threading
import queue
from pynput.keyboard import Controller, GlobalHotKeys

class AutoTyper:
    def __init__(self, type_delay=0.02):
        self.keyboard = Controller()
        self.text_queue = queue.Queue()
        self.abort_event = threading.Event()
        self.type_delay = type_delay  # Delay between keystrokes in seconds

    def feed_stream(self, text: str):
        """
        Your transcription module will call this function to push new text.
        """
        if not self.abort_event.is_set():
            self.text_queue.put(text)

    def _typing_worker(self):
        """
        Runs in a background thread, consuming text from the queue and typing it.
        """
        while not self.abort_event.is_set():
            try:
                # Wait for text from the stream (timeout allows checking the abort_event)
                text_chunk = self.text_queue.get(timeout=0.5)
                
                for char in text_chunk:
                    # Instant failsafe check before every single keystroke
                    if self.abort_event.is_set():
                        print("\n[!] Typing aborted mid-stream.")
                        break
                    
                    self.keyboard.type(char)
                    time.sleep(self.type_delay) 
                
                self.text_queue.task_done()
            except queue.Empty:
                continue

    def _trigger_failsafe(self):
        """
        Activates when the failsafe hotkey is pressed.
        """
        print("\n[!] FAILSAFE TRIGGERED. Stopping operations immediately.")
        self.abort_event.set()

    def start(self):
        """
        Starts the typing worker and the global hotkey listener.
        """
        # Start the typing consumer thread
        typing_thread = threading.Thread(target=self._typing_worker, daemon=True)
        typing_thread.start()

        print("[*] AutoTyper started. Waiting for text stream...")
        print("[*] Press 'Ctrl + C' anywhere on your system to abort.")

        # Start the global failsafe listener
        # Note: <ctrl>+c globally might interfere with your normal copy/paste. 
        # You can change this to '<esc>' or '<ctrl>+<shift>+c' if needed.
        hotkey_map = {
            '<ctrl>+c': self._trigger_failsafe,
            '<esc>': self._trigger_failsafe
        }
        with GlobalHotKeys(hotkey_map) as hotkey_listener:
            hotkey_listener.join()


# ==========================================
# Example Usage & Integration
# ==========================================
if __name__ == "__main__":
    typer = AutoTyper(type_delay=0.03)

    # 1. We simulate your voice transcription module running in its own thread
    def mock_transcription_stream(auto_typer_instance):
        mock_phrases = [
            "Hello, this is a test of the automated typing system. ",
            "It takes streamed text and types it out alphanumerically. ",
            "If things go wrong, we can hit the failsafe to stop immediately."
        ]
        
        time.sleep(2) # Give user a moment to focus on a text editor
        for phrase in mock_phrases:
            if auto_typer_instance.abort_event.is_set():
                break
            print(f"\n[Transcriber] Streamed in: '{phrase}'")
            auto_typer_instance.feed_stream(phrase)
            time.sleep(1.5) # Simulate the time it takes to speak/transcribe

    stream_thread = threading.Thread(target=mock_transcription_stream, args=(typer,), daemon=True)
    stream_thread.start()

    # 2. Start the typer (This blocks the main thread with the hotkey listener)
    typer.start()

#
#
#Hello, this is a test of the automated typing system. It takes streamed text and types it out alphanumeric