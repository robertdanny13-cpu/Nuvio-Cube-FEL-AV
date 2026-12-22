# Nuvio Cube FEL + audio fixes (Fire TV Cube 3)

Eén Magisk/Zygisk-module voor de **originele** Nuvio-apps op de Fire TV Cube 3 (gazelle, Fire OS 7), zonder
de app aan te passen. Hij combineert:

1. **Dolby Vision Profile 7 FEL** — de Cube3-NuvioPatchModule van
   [daivietpda](https://github.com/daivietpda/Cube3-NuvioPatchModule) (afgeleid van
   [kushmint](https://github.com/kushmint/ONN4k-NuvioPatchModule)), met `libdvfelplay.so` en `/dev/dvfel` van de
   [Fire TV AV-module van signde](https://github.com/signde/firetv-passthrough).
2. **Seamless-branching-fix (EOS-filter)** — haalt end-of-sequence/end-of-bitstream-NAL's (type 36/37, ook in de
   enhancement layer) uit elke frame voordat FEL en de decoder ze zien. Zonder deze fix wordt de tv bij
   seamless-branching-naden (bijv. Avatar 2009 rond 1:29:56) ongeveer 2 seconden zwart.
3. **Audiofixes van Nuvio Arc FEL**:
   - grotere buffers voor raw TrueHD (2,25 MB), DTS-HD (3,1 MB) en DTS (256 KB) bij de Android-packer;
   - DTS-lipsync +130 ms (raw DTS en DTS die de app als IEC 61937 verpakt);
   - TrueHD-lipsync +130 ms voor TrueHD die de app als IEC 61937 verpakt (IEC-packer van Arc).
   Raw TrueHD en DD/DD+ blijven ongemoeid: die corrigeert de Fire TV AV-module al.

Laadt alleen in `com.nuvio.app`, `com.nuvio.tv`, `com.nuvio.tv.test` (Nuvio Arc) en hun debug-varianten.
Nuvio Arc FEL (`com.nuvio.tv.test.fel`) en Nuvio FEL (`com.nuvio.tv.felorig`) hebben dit al ingebouwd en worden
niet geraakt.

**Deze module vervangt** `cube3_nuvio_fel` (daivietpda) en `nuvio_cube_audiofix`: bij installatie worden die
uitgeschakeld, zodat niets dubbel in dezelfde app haakt.

## Nodig

- Fire TV Cube 3, geroot met Magisk, **Zygisk aan**.
- De Fire TV AV-module van signde (v0.2.8 of nieuwer), met `/dev/dvfel`.
- In Nuvio / Arc: **Dolby Vision-afhandeling op Off (native)**.

## Installeren

```sh
adb push nuvio-cube-fel-av-<versie>.zip /data/local/tmp/
adb shell su -c "magisk --install-module /data/local/tmp/nuvio-cube-fel-av-<versie>.zip"
adb reboot
```

De instellingen-app **Nuvio FEL + audio** wordt meegeïnstalleerd (bij je apps). Daarin zet je elk onderdeel aan
of uit; de app heeft root nodig. Lukt de automatische installatie niet, installeer dan `settings.apk` uit de zip.

**Melding in beeld:** zodra FEL bij het afspelen actief wordt, toont de app kort "Dolby Vision FEL".
Open de app één keer na installatie, anders komt de melding niet aan.

**Statistiekpaneel van Nuvio Arc:** bij een FEL-film (Dolby Vision op Off (native)) toont de DV-regel
`Profile 7.6 FEL · BL + EL · FEL via system module` pas zodra FEL echt actief is geworden (de module zet dan een
merkteken dat Arc herkent). Staat er `EL decode not confirmed`, dan is FEL niet gestart. Arc onthoudt dit per
sessie: na één film met FEL blijft de regel staan tot je Arc afsluit.

Controleren: `adb shell logcat -s NuvioFEL NuvioAudioFix dvfelplay` en een film starten. Je ziet o.a.
`settings: fel=1 eos_filter=1 ...`, `FEL on: 3840x2160`, en bij een naad `EOS filter: removed ...`.

## Onderdelen uitzetten zonder de app

Leeg bestand in `/data/adb/modules/nuvio_cube_fel_av/`, daarna de app opnieuw starten:
`disable_fel`, `disable_eos`, `disable_buffers`, `disable_dts_sync`, `disable_iec_sync`, `disable_notify`.

## Licentie

GPL-3.0-or-later (de FEL-delen en `libdvfelplay` zijn GPL-2.0-or-later; zie LICENSE en de bronnen hierboven).
`jni/zygisk.hpp` is de Zygisk-API-header van John Wu (eigen, vrije licentie). Niet getest door de makers van de
onderdelen in deze combinatie; persoonlijk project.
