# DiskBenchBox

Misst die Lese- und Schreibleistung von Laufwerken (SSD, Festplatte, USB, Netzlaufwerk, RAM-Disk).

**Download:** portable Fassung unter [Releases](https://github.com/MatzeRunner8/DiskBenchBox/releases).
English: [README.md](README.md)

<p align="center">
  <img src="docs/screenshots/main-dark-de.png" alt="Hauptfenster von DiskBenchBox im dunklen Design mit Ergebnissen für vier Tests, Lesen blau und Schreiben orange" width="640">
</p>

- **Portabel:** eine einzige Datei `DiskBenchBox.exe`, die Einstellungen liegen in `DiskBenchBox.ini` daneben.
- **Kein Internet:** keine Verbindung nach außen, keine Aktualisierungsprüfung, keine Statistik.
- **Keine Administratorrechte** nötig.
- Deutsch und Englisch (richtet sich nach Windows), helle und dunkle Darstellung.

## Bedienung

1. Oben das Laufwerk wählen (oder „Ordner wählen …“), daneben Größe der Testdatei, Zahl der Durchläufe und die Einheit.
2. „Alle Tests“ startet alles, die vier Knöpfe links starten einen einzelnen Test (erst Lesen, dann Schreiben).
3. Datei → „Ergebnis kopieren“ (Strg+C) oder „Ergebnis als Text speichern …“ (Strg+S) gibt die Werte als Text aus,
   „Ergebnis als Bild speichern …“ (Strg+B) legt den Fensterinhalt als PNG ab.

Unter Einstellungen: Profil (Standard oder NVMe-SSD), Messdauer je Durchlauf, Pause zwischen den Tests,
Testdaten (Zufall oder Nullen), Sprache und Darstellung.

## Die Tests

| Name | Bedeutung |
|------|-----------|
| SEQ1M Q8T1 | fortlaufend, 1-MiB-Blöcke, 8 Aufträge gleichzeitig, 1 Thread |
| SEQ1M Q1T1 | fortlaufend, 1-MiB-Blöcke, 1 Auftrag |
| RND4K Q32T1 | wahlfrei, 4-KiB-Blöcke, 32 Aufträge gleichzeitig |
| RND4K Q1T1 | wahlfrei, 4-KiB-Blöcke, 1 Auftrag |

Das Profil „NVMe-SSD“ ersetzt die mittleren beiden durch SEQ128K Q32T1 und RND4K Q32T16.

## So wird gemessen

- Auf dem Ziel entsteht der Ordner `DiskBenchBox-XXXXXXXX` mit der Datei `bench.tmp`. Sie wird nach dem Lauf
  wieder gelöscht, auch bei Abbruch. Stürzt das Programm ab, löscht Windows die Datei; zurück bleibt nur der leere Ordner.
- Die Datei wird mit Zufallsdaten gefüllt (jeder Block anders), die Dateisystem-Komprimierung wird für sie abgeschaltet.
- Alle Zugriffe laufen ohne Windows-Cache (`FILE_FLAG_NO_BUFFERING`), gemessen wird also der Datenträger.
- Je Test gibt es einen Vorlauf von 1 Sekunde, danach die eingestellte Zahl an Durchläufen. Angezeigt wird der
  beste Durchsatz und die kleinste mittlere Antwortzeit.
- MB/s = 1.000.000 Bytes je Sekunde.

Schreibtests belasten den Datenträger: Ein voller Lauf mit 1 GiB und 3 Durchläufen schreibt je nach
Geschwindigkeit viel: bei einer schnellen NVMe-SSD rund 100 GB.

## Hintergrund

DiskBenchBox erledigt dieselbe Aufgabe wie CrystalDiskMark und verwendet dieselben bekannten Testnamen, damit sich
Ergebnisse vergleichen lassen. Es ist ein eigenständiges Programm mit eigenem Code, eigenem Messmodul und eigener
Oberfläche und enthält keinen Code aus CrystalDiskMark oder Microsoft DiskSpd. Im Vergleich auf einer NVMe-SSD lag
der Durchsatz wenige Prozent neben DiskSpd.

## Bauen

`build.bat` (Visual Studio 2026 mit C++). Ergebnis: `build\bin\DiskBenchBox.exe`.
`build\test\benchcli.exe <Ordner> [MiB] [Sekunden] [seq|rnd:<KiB>:<Q>:<T>[:r|:w] ...]` prüft das Messmodul ohne Oberfläche.
Die Versionsnummer steht nur in `src\version.h`.

## Lizenz

MIT, siehe [LICENSE](LICENSE).
