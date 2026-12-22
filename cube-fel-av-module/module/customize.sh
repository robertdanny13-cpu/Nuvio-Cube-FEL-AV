#!/system/bin/sh
ui_print "- Nuvio Cube FEL + audio fixes"
# This module contains everything of these two; running them together would hook the same app twice.
for old in cube3_nuvio_fel nuvio_cube_audiofix; do
  if [ -d "/data/adb/modules/$old" ] && [ ! -e "/data/adb/modules/$old/disable" ]; then
    touch "/data/adb/modules/$old/disable"
    ui_print "- Module $old uitgeschakeld (zit in deze module). Verwijder hem in Magisk als je wilt."
  fi
done
if [ -f "$MODPATH/settings.apk" ]; then
  ui_print "- Instellingen-app installeren"
  TMP=/data/local/tmp/nuvio-felav-settings.apk
  cp -f "$MODPATH/settings.apk" "$TMP" && chmod 644 "$TMP"
  if pm install -r "$TMP" >/dev/null 2>&1; then
    ui_print "  geinstalleerd: 'Nuvio FEL + audio' staat bij je apps"
  else
    ui_print "  niet gelukt: installeer settings.apk uit de modulemap zelf"
  fi
  rm -f "$TMP"
fi
ui_print "- Zygisk moet aan staan in Magisk. Herstart na installatie."
