# DiRT Rally 2.0 für Sim-QVFR

Community-Mod für [Sim-QVFR](https://github.com/Williem3/Sim-QVFR). Ziel: Quad-View mit Eye-Tracking und View-Crop.

**Stand: 0.4.0, View-Crop und Platz für den Fokusbereich.** Das Spiel zeichnet nur noch den eingestellten Ausschnitt, in voller Schärfe. Quad-View (scharfer Fokusbereich) und Eye-Tracking fehlen noch.

## Modus

In den Einstellungen der Mod, gilt ab dem nächsten Spielstart:

| Modus | Wirkung |
| --- | --- |
| View-Crop (Standard) | Ausschnitt aus der Seite „View crop“, volle Schärfe |
| Nur Randbild | Test: Ausschnitt in der Randauflösung (`periphery_scale`), überall unscharf |
| Original | wie ohne Mod, zum Vergleich |

Den Crop vor dem Spielstart einstellen. Ob DiRT Rally 2.0 einer Änderung während des Spiels folgt, ist noch nicht geprüft.

## Voraussetzungen

- Sim-QVFR 2.0.6 oder neuer
- OpenComposite als `openvr_api.dll` im Spielordner
- Start über den Sim-QVFR-Launcher, nicht über Steam
- Kein bekannter Anti-Cheat-Dienst aktiv (auch nicht von anderen Spielen, z. B. PunkBuster `PnkBstrA`). Sonst lädt Sim-QVFR keine unsignierten Mods.

## Performance-Overlay

Ein- und ausschalten mit der Overlay-Taste aus dem Launcher (**Headset › Hotkeys**, Standard Strg+Alt+P). Die Fokuswerte im Headset-Menü haben noch keine Wirkung, die Randauflösung nur im Modus „Nur Randbild“.

## Bauen

Benötigt Visual Studio 2022 (C++) und CMake. Das SDK liegt unter `sdk/`.

```
cmake -S mod -B build -A x64
cmake --build build --config Release
ctest --test-dir build -C Release
cmake --build build --config Release --target sqvfr_mod_zip_dr2
```

## Entwicklermodus

In `sim-qvfr.ini` stehen unter `[mods]` `developer_mode=1` und `developer_folder=<Projekt>\build\mods\Release`. Neue Builds laden damit ohne Freigabe. Zum Abschalten `developer_mode=0` setzen. Die Datei vor der Änderung liegt in `backup/`.

## Hinweise

- Die Mod arbeitet nur auf D3D11-Ebene und ändert weder Code noch Speicher des Spiels.
- Online-Nutzung geschieht auf eigenes Risiko.
- Der Link unter `source` in `mod.json` ist ein Platzhalter und muss vor einer Weitergabe ersetzt werden.
- Aufgezeichnete Shader und Analysedateien gehören nicht in ein öffentliches Repository.
