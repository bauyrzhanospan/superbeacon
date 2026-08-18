import serial
import time
import sys

def reset_to_bootloader(port, baud=4800):
    """Force ESP32 into bootloader mode using DTR/RTS"""
    try:
        ser = serial.Serial(port, baud, timeout=1)
        print(f"[*] Connected to {port}")
        
        # Pull both DTR and RTS low to reset
        print("[*] Resetting device...")
        ser.dtr = False
        ser.rts = False
        time.sleep(0.5)
        
        # Pull RTS low, DTR high to enter bootloader
        print("[*] Entering bootloader mode...")
        ser.dtr = True
        ser.rts = False
        time.sleep(0.5)
        
        ser.close()
        print("[?] Bootloader mode activated")
        return True
    except Exception as e:
        print(f"[!] Error: {e}")
        return False

if __name__ == "__main__":
    port = sys.argv[1] if len(sys.argv) > 1 else "COM6"
    reset_to_bootloader(port)
