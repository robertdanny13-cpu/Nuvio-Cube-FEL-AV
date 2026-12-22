# Nuvio Cube audio fixes (Fire TV Cube 3)

Een Magisk-module met Zygisk die de audiofixes uit **Nuvio Arc FEL** toepast op de **originele**
Nuvio-apps, zonder de app aan te passen. Hij laadt alleen in:

- `com.nuvio.tv.test` (Nuvio Arc van ysosrs123)
- `com.nuvio.tv` en `com.nuvio.app` (Nuvio)

Nuvio Arc FEL (`com.nuvio.tv.test.fel`) en Nuvio FEL (`com.nuvio.tv.felorig`) hebben deze fixes al ingebouwd
en worden niet geraakt.

## Wat hij doet (alles staat standaard aan)

| Fix | Wat |
|---|---|
| **Grotere buffers** | Raw TrueHD 2,25 MB, DTS-HD 3,1 MB, DTS 256 KB (Android-packer), tegen underruns. |
| **DTS-lipsync +130 ms** | Raw DTS (Android-packer) en DTS die de app zelf als IEC 61937 verpakt. |
| **IEC-lipsync +130 ms** | TrueHD (MAT) die de app zelf als IEC 61937 verpakt (IEC-packer van Arc). |

Niet aangeraakt, omdat de **Fire TV AV-module van signde** die al corrigeert: raw TrueHD (Android-packer)
en DD/DD+. Zo wordt niets dubbel gecorrigeerd.

Het 1 seconde vooruit schrijven van Arc FEL kan niet via een module (dat zit in de app); de grotere buffer
geeft de app wel ruimte om tot zijn eigen grens (ongeveer 200 ms) te vullen in plaats van ongeveer 40 ms.

## Nodig

- Fire TV Cube 3, geroot met Magisk, **Zygisk aan** (Magisk → Instellingen → Zygisk, herstarten).
- De Fire TV AV-module van signde (v0.2.8 of nieuwer).
- Werkt naast de Cube3-NuvioPatchModule van daivietpda (die doet de FEL, deze het geluid).

## Installeren

```sh
adb push nuvio-cube-audiofix-<versie>.zip /data/local/tmp/
adb shell su -c "magisk --install-module /data/local/tmp/nuvio-cube-audiofix-<versie>.zip"
adb reboot
```

Controleren: `adb shell logcat -s NuvioAudioFix` en een film starten. Je ziet regels zoals
`installed: buffers=1 dts_sync=1 iec_sync=1`, `stream buffer ... -> ... bytes` en `play position +130 ms`.

## Instellingen-app

De module installeert de app **Nuvio audio fixes** mee (bij je apps op de Fire TV). Daarin zet je elke fix
aan of uit en kun je Nuvio / Arc afsluiten zodat een wijziging meteen geldt. De app heeft root nodig: sta dat
toe als Magisk erom vraagt. Lukt de automatische installatie niet, installeer dan `settings.apk` uit de zip.

## Een fix uitzetten zonder de app

Maak een leeg bestand in de modulemap en start de app opnieuw:

```sh
adb shell su -c "touch /data/adb/modules/nuvio_cube_audiofix/disable_buffers"
adb shell su -c "touch /data/adb/modules/nuvio_cube_audiofix/disable_dts_sync"
adb shell su -c "touch /data/adb/modules/nuvio_cube_audiofix/disable_iec_sync"
```

Weer aanzetten: het bestand verwijderen (`rm` in plaats van `touch`). Hele module uit: Magisk → Modules.

## Licentie

GPL-3.0-or-later. `jni/zygisk.hpp` is de Zygisk-API-header van John Wu (eigen, vrije licentie).
