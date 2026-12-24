"""
serial_handler.py
------------------
UART üzerinden bootloader ile konuşan düşük seviyeli katman.
GUI (main.py) bu sınıfı bir arka plan thread'i içinde çağırır,
böylece uzun süren aktarım pencereyi kilitlemez.
"""

import time
import serial

import protocol as proto


class TransferError(Exception):
    """Aktarım sırasında kurtarılamayan bir hata oluştuğunda fırlatılır."""
    pass


class BootloaderTransfer:
    def __init__(self, port: str, baudrate: int = 115200, log_fn=None):
        """
        log_fn: (str) -> None şeklinde bir callback; GUI'ye satır satır durum
        mesajı basmak için kullanılır (örn. self.log_signal.emit).
        """
        self.port = port
        self.baudrate = baudrate
        self.log = log_fn or (lambda msg: None)
        self.ser = None

    # ---------------- Bağlantı ----------------
    def connect(self):
        self.ser = serial.Serial(
            port=self.port,
            baudrate=self.baudrate,
            bytesize=8,
            parity='N',
            stopbits=1,
            timeout=proto.CHUNK_ACK_TIMEOUT_S,
        )
        self.log(f"Port açıldı: {self.port} @ {self.baudrate} bps")

    def close(self):
        if self.ser and self.ser.is_open:
            self.ser.close()

    # ---------------- Adım 1: Handshake (ICD Bölüm 5.1) ----------------
    def handshake(self) -> bool:
        """0x55 gönderir, 10 saniyelik pencere içinde 0x9A bekler.
        Kart her an dinlemede olabileceği için sinyal periyodik tekrar gönderilir."""
        self.log("Handshake gönderiliyor (0x55)...")
        deadline = time.time() + proto.HANDSHAKE_TIMEOUT_S
        self.ser.reset_input_buffer()

        while time.time() < deadline:
            self.ser.write(bytes([proto.SIG_HANDSHAKE_REQ]))
            response = self.ser.read(1)
            if response == bytes([proto.SIG_HANDSHAKE_ACK]):
                self.ser.reset_input_buffer()
                self.log("Handshake başarılı, kart güncelleme modunda.")
                return True
            # kısa bir bekleme sonrası tekrar dene (kart henüz hazır olmayabilir)
            time.sleep(0.3)

        self.log("Handshake zaman aşımına uğradı — kart cevap vermedi.")
        return False

    def send_reset_request(self) -> bool:
        """Application'a 0x50 gönderir; application bunu görünce kendini resetler.
        Kartın o an application'da mı bootloader'da mı olduğunu bilmemize gerek yok —
        bootloader bu komutu tanımadığı için görmezden gelir, zararsızdır."""
        self.log("Reset isteği gönderiliyor (0x50)...")
        try:
            self.ser.write(bytes([proto.CMD_RESET_REQUEST]))
            return True
        except Exception as e:
            self.log(f"Reset isteği gönderilemedi: {e}")
            return False

    
    # ---------------- Adım 2: Firmware boyutu bildirimi (ICD Bölüm 5.2) ----------------
    def send_fw_size(self, fw_size: int) -> bool:
        if fw_size > proto.APP_CAPACITY:
            self.log(f"Dosya çok büyük: {fw_size} byte > kapasite {proto.APP_CAPACITY} byte")
            return False

        self.log(f"Firmware boyutu bildiriliyor: {fw_size} byte")
        packet = proto.build_fw_size_packet(fw_size)
        self.ser.write(packet)

        old_timeout = self.ser.timeout
        self.ser.timeout = 5.0   # Meta sayfa silme işlemi için daha cömert süre
        response = self.ser.read(1)
        self.ser.timeout = old_timeout
        if response == bytes([proto.CMD_FW_SIZE_ACK]):
            self.log("Kart boyutu kabul etti.")
            return True
        elif response == bytes([proto.CMD_FW_SIZE_NACK]): #bu neden geliyor bunu araştır çok hata veriyor
            self.log("Kart boyutu reddetti (sığmıyor).")
            return False
        else:
            self.log("Boyut bildirimine cevap alınamadı (timeout).")
            return False

    # ---------------- Adım 3: Tek bir chunk gönder + retry (ICD Bölüm 5.3, 5.4, 7.1) ----------------
    def send_chunk(self, chunk_index: int, chunk_data: bytes) -> bool:
        packet = proto.build_fw_data_packet(chunk_index, chunk_data)

        for attempt in range(1, proto.MAX_RETRIES + 1):
            self.ser.write(packet)
            response = self.ser.read(3)  # ACK: 2 byte, NACK: 3 byte -> en fazlasını oku

            if len(response) >= 2 and response[0] == proto.CMD_ACK and response[1] == chunk_index:
                return True  # başarılı, sıradaki chunk'a geç

            if len(response) >= 3 and response[0] == proto.CMD_NACK and response[1] == chunk_index:
                err = response[2]
                self.log(f"Chunk {chunk_index}: NACK ({proto.ERROR_MESSAGES.get(err, 'bilinmeyen hata')}), "
                          f"deneme {attempt}/{proto.MAX_RETRIES}")
                continue  # tekrar dene

            self.log(f"Chunk {chunk_index}: cevap alınamadı (timeout), deneme {attempt}/{proto.MAX_RETRIES}")
            # timeout da retry sebebi

        return False  # 3 denemede de başarısız

    # ---------------- Adım 4: Tüm chunk'ları sırayla gönder ----------------
    def send_all_chunks(self, chunks, progress_fn=None, should_stop=None) -> bool:
        """progress_fn: (index:int, total:int) -> None ; ilerleme çubuğunu güncellemek için.
        should_stop: () -> bool ; her chunk öncesi kontrol edilir, True dönerse aktarım
        kullanıcı isteğiyle (Durdur butonu) güvenle sonlandırılır."""
        total = len(chunks)
        for index, chunk_data in enumerate(chunks):
            if should_stop and should_stop():
                self.log("Aktarım kullanıcı tarafından durduruldu.")
                self.abort()
                return False

            ok = self.send_chunk(index, chunk_data)
            if not ok:
                self.log(f"Chunk {index} 3 denemede de başarısız oldu. Aktarım durduruluyor.")
                self.abort()
                return False
            if progress_fn:
                progress_fn(index + 1, total)
        return True

    # ---------------- Adım 5: Bitiş sinyali + genel CRC32 (ICD Bölüm 5.5) ----------------
    def send_fw_end(self, fw_crc32: int) -> bool:
        self.log("Aktarım tamamlandı, genel CRC32 gönderiliyor...")
        packet = proto.build_fw_end_packet(fw_crc32)
        self.ser.write(packet)

        response = self.ser.read(1)
        if response == bytes([proto.CMD_FW_END_ACK]):
            self.log("Genel CRC32 doğrulandı. Application geçerli olarak işaretlendi.")
            return True
        elif response == bytes([proto.CMD_FW_END_NACK]):
            self.log("Genel CRC32 uyuşmadı! Application GEÇERSİZ kaldı.")
            return False
        else:
            self.log("Bitiş onayı alınamadı (timeout).")
            return False

    def abort(self):
        try:
            self.ser.write(bytes([proto.CMD_ABORT]))
            self.log("CMD_ABORT gönderildi, aktarım güvenli şekilde sonlandırıldı.")
        except Exception:
            pass

    # ---------------- Tüm akışı tek fonksiyonda birleştir ----------------
    def run_full_transfer(self, fw_bytes: bytes, progress_fn=None, should_stop=None,
                        do_handshake: bool = True, do_fw_size: bool = True) -> bool:
        if do_handshake and not self.handshake():
            raise TransferError("Handshake başarısız — kart bulunamadı veya yanıt vermedi.")

        if do_fw_size:
            if not self.send_fw_size(len(fw_bytes)):
                raise TransferError("Firmware boyutu reddedildi.")

        chunks = proto.split_into_chunks(fw_bytes)
        if not self.send_all_chunks(chunks, progress_fn=progress_fn, should_stop=should_stop):
            raise TransferError("Chunk aktarımı tamamlanamadı (retry limiti aşıldı ya da durduruldu).")

        fw_crc32 = proto.crc32_standard(fw_bytes)
        if not self.send_fw_end(fw_crc32):
            raise TransferError("Genel CRC32 doğrulaması başarısız — application geçersiz kaldı.")

        return True