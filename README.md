# DiRT Rally 2.0 für Sim-QVFR

**Deutsch** | [English](README.en.md)

Inoffizielle Community-Mod für [Sim-QVFR](https://github.com/Williem3/Sim-QVFR): Quad-View mit Eye-Tracking und View-Crop für DiRT Rally 2.0 in VR.

**Experimentell.** Randbild in reduzierter Auflösung, scharfer Fokusbereich mit Eye-Tracking, dazu der View-Crop. Bekannte Grenzen stehen unten.

## Voraussetzungen

- [Sim-QVFR](https://github.com/Williem3/Sim-QVFR) 2.0.6 oder neuer
- OpenComposite: dessen `openvr_api.dll` ersetzt die Datei im Spielordner. Sie liegt weder Sim-QVFR noch dieser Mod bei, vorher das Original sichern. Die Startprüfung im Launcher zeigt, ob die richtige Datei da ist, und verlinkt eine Anleitung.
- Start über den Sim-QVFR-Launcher, nicht über Steam
- Kein bekannter Anti-Cheat-Dienst aktiv, auch nicht von anderen Spielen (z. B. PunkBuster `PnkBstrA`). Sonst lädt Sim-QVFR keine unsignierten Mods.

## Installation

1. Beim [neuesten Release](https://github.com/raspberryHub/Sim-QVFR-DirtRally_2.0_mod/releases/latest) die Datei `sqvfr-mod-dirtrally2-<Version>.zip` herunterladen und nicht entpacken. „Source code“ ist nur der Quelltext.
2. Das Zip auf das Fenster des Sim-QVFR-Launchers ziehen und die Mod dort freigeben.
3. Crop, Randauflösung und Fokusdichte einstellen, dann das Spiel über den Launcher starten.

Neue Versionen findet der Launcher unter **Settings › Mods** (Check for Updates). Die Mod ist nicht signiert, deshalb braucht jede neue Version eine neue Freigabe. Fehler lassen sich im Launcher über **Get help › Report an issue…** melden.

## Modus

In den Einstellungen der Mod (**Mode**; sie sind auf Englisch), gilt ab dem nächsten Spielstart:

| Modus | Wirkung |
| --- | --- |
| Quad View (Standard) | Randbild in der Randauflösung, scharfer Fokusbereich folgt dem Blick, View-Crop wirkt mit |
| View crop | Ausschnitt aus der Seite „View crop“, volle Schärfe |
| Periphery only | Test: Ausschnitt in der Randauflösung (`periphery_scale`), überall unscharf |
| Original | wie ohne Mod, zum Vergleich |

Crop, Randauflösung und Fokusdichte vor dem Spielstart einstellen.

### Schärfung

Unter **Picture › Resolution** oder im Headset-Menü, wirkt sofort. Sie schärft nur den Fokusbereich im Modus „Quad View“ und läuft zu dessen Rand hin aus. 0 % ist aus. Niedrig anfangen (etwa 10 %): Zu viel lässt feines Laub und Zäune flimmern. Die Farbkorrektur von Sim-QVFR ist damit ebenfalls verfügbar.

### Form des Fokusbereichs

Unter **Picture › Foveation** oder im Headset-Menü, wirkt sofort. Mit runden Ecken oder einer eigenen Form zeichnet das Spiel die Pixel außerhalb der Form nicht mit. Das spart GPU-Zeit, je nach Szene unterschiedlich viel. Beim einfachen Rechteck gibt es nichts zu sparen.

### Grenzen des Fokusbereichs

- Sonnenschatten berechnet das Spiel dort in der Auflösung des Fokusbereichs. Umgebungsschatten und Belagsdetails der Strecke (z. B. Reifenspuren) werden aus dem Randbild hochgerechnet: saubere Kanten an Gegenständen, aber nicht mehr Details im Schatten selbst. Spiegelungen haben die Auflösung des Randbilds.
- Beide Fokusbereiche treffen sich dort, wo du hinschaust, auch im nahen Cockpit. Die Entfernung kommt aus der Tiefe des Spiels (Außenwelt und Cockpit).
- Belichtung und Farben leitet die Mod aus dem fertigen Augenbild ab, Dunst und Leuchten übernimmt sie nur großflächig.
- Einblendungen im Bild bleiben so scharf wie das Randbild.
- Jeder Zeichenaufruf der Szene läuft doppelt. Das kostet CPU-Zeit.

## Performance-Overlay

Ein- und ausschalten mit der Overlay-Taste aus dem Launcher (**Headset › Hotkeys**, Standard Strg+Alt+P). Die Größe des Fokusbereichs wirkt im Modus „Quad View“ sofort, die Auflösungen ab dem nächsten Spielstart.

## Fehlersuche

**Analyse:** In den Einstellungen der Mod (**Record analysis**), standardmäßig aus. Eingeschaltet protokolliert sie alle paar Sekunden, wie das Spiel ein Bild aufbaut. Am Bild ändert sie nichts.

**Serienaufnahme:** Im Modus „Quad View“ mit Strg+Alt+B: sechs Bilder des linken Auges in Folge, samt den Zwischenstufen, nach `games/dr2/logs/captures/burst-…` im Sim-QVFR-Ordner (etwa 250 MB). Ein Ton beim Start, ein zweiter, wenn alles geschrieben ist. Das Spiel steht dabei kurz.

## Selbst bauen

Nur nötig, wenn du die Mod ändern willst. Zum Spielen reicht das Zip aus dem Release.

Benötigt Visual Studio 2022 (C++) und CMake. Das SDK liegt unter `sdk/`.

```
cmake -S mod -B build -A x64
cmake --build build --config Release
ctest --test-dir build -C Release
cmake --build build --config Release --target release
```

Der letzte Befehl legt das fertige Zip in `releases/` ab. Die Tests laufen ohne das Spiel.

## Hinweise

- Die Mod arbeitet nur auf D3D11-Ebene und ändert weder Code noch Speicher des Spiels.
- Online-Nutzung geschieht auf eigenes Risiko: Anti-Cheat-Systeme können auf jedes Werkzeug im Spielprozess reagieren.
- Aufgezeichnete Shader und Bilder stammen aus dem Spiel und gehören nicht in dieses Repository oder in Fehlermeldungen.
- Kein Produkt von Codemasters oder EA und nicht mit ihnen verbunden.

## Lizenz

[MIT](LICENSE). Das SDK unter `sdk/` steht unter seiner [eigenen MIT-Lizenz](sdk/sqvfr-sdk-2.0.6/LICENSE), die OpenXR-Header darin unter den [Lizenzen von Khronos](sdk/sqvfr-sdk-2.0.6/licenses/).
