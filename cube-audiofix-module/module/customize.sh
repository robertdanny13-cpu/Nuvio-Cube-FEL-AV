#!/system/bin/sh
# Installs the settings app that ships in the module (best effort; it can also be installed by hand).
ui_print "- Nuvio Cube audio fixes"
if [ -f "$MODPATH/settings.apk" ]; then
  ui_print "- Instellingen-app installeren"
  TMP=/data/local/tmp/nuvio-audiofix-settings.apk
  cp -f "$MODPATH/settings.apk" "$TMP" && chmod 644 "$TMP"
  if pm install -r "$TMP" >/dev/null 2>&1; then
    ui_print "  geinstalleerd: 'Nuvio audio fixes' staat bij je apps"
  else
    ui_print "  niet gelukt: installeer settings.apk uit de modulemap zelf"
  fi
  rm -f "$TMP"
fi
ui_print "- Zygisk moet aan staan in Magisk. Herstart na installatie."
