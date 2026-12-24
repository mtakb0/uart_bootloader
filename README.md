# STM32 UART Bootloader

STM32F030R8 (STM32F0308-DISCO) için UART üzerinden firmware güncelleyen bootloader ve PC tarafındaki PyQt5 gönderim aracı. Güncelleme yarıda kalırsa veya elektrik kesilirse önceki sürüm yedekten geri yüklenir.

## Özellikler

- 256 byte'lık paketlerle aktarım, paket başına CRC16-CCITT ve en fazla 3 deneme
- Tüm firmware için CRC32 doğrulaması
- Güncellemeden önce çalışan sürümün yedeklenmesi, gerekirse açılışta geri yüklenmesi
- İki sayfada dönüşümlü tutulan metadata (`READY`, `BACKUP`, `LOADING` durumları)
- Port seçimi, ilerleme çubuğu ve log içeren masaüstü arayüzü

## Klasörler

| Klasör | İçerik |
|---|---|
| `bootloader_stm32 V3` | Bootloader (STM32CubeIDE projesi) |
| `application_stm32 V3` | Örnek uygulama: LED yakıp söndürür, `0x50` gelince kendini resetler |
| `Bootloader GUI V2` | PC tarafı gönderim aracı (Python) |

Bootloader'ın ana dosyaları `Core/Src` altındadır: `bootloader.c` (UART protokolü ve uygulamaya geçiş), `firmware_store.c` (yedekleme, kurtarma, metadata), `flash_port.c` (flash silme ve yazma).

## Flash yerleşimi

| Adres | Boyut | Bölüm |
|---|---|---|
| `0x08000000` | 13 KB | Bootloader |
| `0x08003400` | 24 KB | Çalışan uygulama |
| `0x08009400` | 24 KB | Yedek uygulama |
| `0x0800F800` | 1 KB | Metadata 1 |
| `0x0800FC00` | 1 KB | Metadata 2 |

Uygulama en fazla **24 KB** olabilir ve linker dosyasında `0x08003400` adresine göre derlenmelidir.

## Kurulum ve kullanım

Bağlantı: 3.3 V TTL USB-UART dönüştürücü, USART1 (PA9 TX, PA10 RX, ortak GND), 115200 baud, 8N1.

1. `bootloader_stm32 V3` projesini STM32CubeIDE'de derleyip karta yükle.
2. `application_stm32 V3` projesini derleyip `.bin` çıktısını al.
3. Arayüzü çalıştır:

   ```bash
   cd "Bootloader GUI V2"
   pip install pyqt5 pyserial
   python main.py
   ```

4. COM portunu ve `.bin` dosyasını seç.
5. Kartı resetle, **Bağlan (Handshake)** ve ardından **Aktarımı Başlat** butonuna bas.

Bootloader açılışta 10 saniye handshake bekler. Handshake gelmezse ve geçerli bir uygulama varsa ona geçer. Başarılı güncellemeden sonra yeni uygulama otomatik başlar.

## Protokol

| Adım | PC → Kart | Kart → PC |
|---|---|---|
| Handshake | `0x55` | `0x9A` |
| Boyut | `0x10` + boyut (2 byte) | `0x11` kabul / `0x12` ret |
| Veri | `0x20` + sıra no (1) + veri (256) + CRC16 (2) | `0x21` + sıra no / `0x22` + sıra no + hata kodu |
| Bitiş | `0x30` + CRC32 (4 byte) | `0x31` başarılı / `0x32` başarısız |

Çok byte'lı değerler little-endian gönderilir. Hata kodları: `0x01` CRC uyuşmazlığı, `0x02` flash yazma hatası, `0x03` yanlış paket sırası.

## Geliştiren

Metehan Akbulut
