# MyOS v2 dla ESP32-S3

Otwórz `MyOS.ino` w Arduino IDE. Pliki `.cpp` i `.h` muszą być w tym samym folderze. Zainstaluj pakiet płytek **esp32 by Espressif Systems** oraz biblioteki **Adafruit SSD1306** i **Adafruit GFX Library** z zależnością **Adafruit BusIO**.

Profil kompilacji dla płytki z 16 MB flash i 2 MB Quad SPI PSRAM to **ESP32S3 Dev Module**, **Flash Size 16MB**, **Partition Scheme Default 4MB with spiffs**, **PSRAM QSPI PSRAM** i **USB CDC On Boot Enabled**. LittleFS używa partycji oznaczonej `spiffs` w tym schemacie. Dostosuj opcje do swojej płytki. Przed zmianą schematu partycji zrób kopię danych z dotychczasowego systemu plików.

| Element | Połączenie z `v2` |
|---|---|
| SSD1306 128×64 na I²C | SDA GPIO 8, SCL GPIO 9, adres `0x3C` |
| Joystick | X GPIO 1, Y GPIO 2, przycisk GPIO 4 |
| Buzzer | GPIO 12 |

## Obsługa

- Krótkie naciśnięcie otwiera lub zatwierdza. Przytrzymanie wraca lub anuluje. Na klawiaturze ekranowej **PAGE** przełącza zestaw znaków, **DEL** usuwa znak, a **OK** zatwierdza pole.
- **Text editor** tworzy plik tekstowy. **Files** otwiera istniejący plik do odczytu i edycji. Zapis istniejącego pliku zastępuje jego zawartość. Edytor obsługuje pliki do 4 KiB.
- Jeśli nowy system plików się nie montuje, wybierz **Settings → Initialize LittleFS**. Potwierdzenie pozwala sformatować partycję i usuwa zapisane na niej dane. Przy zwykłym uruchomieniu MyOS nie formatuje partycji automatycznie.
- **Network → Scan Wi-Fi** wyszukuje sieci 2,4 GHz. Po udanym połączeniu MyOS zapisuje konfigurację dla następnego uruchomienia. **Forget Wi-Fi** ją usuwa. **Test HTTPS** sprawdza dostęp do Internetu. Zegar synchronizuje się w tle przez NTP.
- **Terminal** przyjmuje polecenia z klawiatury ekranowej i przez monitor portu szeregowego (**115200**, zakończenie linii **Newline**). Polecenia to `HELP`, `LS`, `MEM`, `IP`, `TIME`, `GET https://example.com/`, `NET` i `CLEAR`. **GET** weryfikuje certyfikat serwera, pokazuje kod HTTP, a na porcie szeregowym wypisuje do 96 bajtów odpowiedzi.
- **Games** zawiera grę z 30-sekundowym limitem. **Paint** przełącza piksele w pamięci RAM. **Music** odtwarza dwie melodie na buzzerze.

## Szybka próba na płytce

1. Uruchom z wyłączonym Wi-Fi. Sprawdź reakcję pulpitu na ruch, kliknięcie i przytrzymanie.
2. Utwórz plik w edytorze, otwórz go w **Files**, zmień treść i sprawdź zapis po restarcie.
3. Na ekranie kalkulatora wpisz `2+3*4` i sprawdź, czy wynik to `14`. Dla `1/0` powinien pojawić się komunikat o błędzie.
4. Połącz z Wi-Fi, poczekaj na zegar, uruchom **Test HTTPS** i sprawdź `GET https://example.com/` w terminalu. Wyłącz punkt dostępowy i sprawdź, czy pulpit nadal działa oraz czy po powrocie sieci urządzenie się połączy.
