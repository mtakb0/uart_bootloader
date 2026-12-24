"""
test_handshake.py
------------------
GUI'den bağımsız, minimal bir handshake testi.
Sadece 0x55 gönderir, gelen HER BAYTI ham (hex) olarak ekrana basar.

Kullanım:
    pip install pyserial
    python test_handshake.py COM5      (kendi COM portunu yaz)
"""

import sys
import time
import serial

if len(sys.argv) < 2:
    print("Kullanım: python test_handshake.py <COM_PORTU>")
    print("Örnek:    python test_handshake.py COM5")
    sys.exit(1)

port = sys.argv[1]
baud = 115200

print(f"Port açılıyor: {port} @ {baud} bps ...")
ser = serial.Serial(port=port, baudrate=baud, bytesize=8, parity='N',
                     stopbits=1, timeout=0.5)
print("Port açıldı. 10 saniye boyunca 0x55 gönderilecek, gelen HER ŞEY basılacak.\n")

start = time.time()
attempt = 0

while time.time() - start < 10:
    attempt += 1
    print(f"[{attempt}] 0x55 gönderiliyor...")
    ser.write(bytes([0x55]))

    response = ser.read(16)  # o an gelen ne varsa oku (en fazla 16 byte)

    if response:
        hex_str = " ".join(f"0x{b:02X}" for b in response)
        print(f"    >>> CEVAP GELDİ: {hex_str}")
    else:
        print("    (cevap yok)")

    time.sleep(0.5)

ser.close()
print("\nBitti. Port kapatıldı.")