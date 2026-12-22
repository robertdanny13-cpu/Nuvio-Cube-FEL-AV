package nl.robertdanny.nuviocubeaudiofix;

import android.app.Activity;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.Switch;
import android.widget.TextView;

import java.io.BufferedReader;
import java.io.InputStreamReader;
import java.io.OutputStream;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/**
 * Settings for the "Nuvio Cube FEL + audio fixes" Magisk module. Each fix is on unless an empty
 * disable_* file exists in the module directory; the module reads them when a Nuvio app starts.
 * Root (su) is needed because the module directory is under /data/adb.
 */
public class MainActivity extends Activity {
    private static final String MODULE_DIR = "/data/adb/modules/nuvio_cube_fel_av";
    private static final String[] APPS = {"com.nuvio.tv.test", "com.nuvio.tv", "com.nuvio.app"};

    private static final String[][] FIXES = {
        {"disable_fel", "Dolby Vision FEL (Profile 7)",
            "Volledige FEL in de originele Nuvio / Arc via /dev/dvfel. Zet Dolby Vision-afhandeling in de app op Off (native)."},
        {"disable_eos", "Seamless-branching-fix (EOS-filter)",
            "Haalt end-of-sequence-markeringen uit de video (bijv. Avatar), zodat de tv niet ~2 s zwart wordt. Werkt alleen met FEL aan."},
        {"disable_buffers", "Grotere audiobuffers",
            "Raw TrueHD en DTS via de Android-packer: ongeveer 1 seconde buffer in plaats van een paar frames, tegen underruns."},
        {"disable_dts_sync", "DTS-lipsync +130 ms",
            "DTS via de Android-packer en via de IEC-packer van de app. De Fire TV AV-module corrigeert DTS niet."},
        {"disable_iec_sync", "TrueHD-lipsync +130 ms (IEC-packer)",
            "TrueHD dat de app zelf verpakt (IEC-packer van Arc). Raw TrueHD corrigeert de Fire TV AV-module al."},
        {"disable_notify", "Melding \"Dolby Vision FEL\" in beeld",
            "Korte melding \"Dolby Vision FEL\" in beeld zodra FEL bij het afspelen actief wordt."},
    };

    private final ExecutorService io = Executors.newSingleThreadExecutor();
    private final Handler main = new Handler(Looper.getMainLooper());
    private final Switch[] switches = new Switch[FIXES.length];
    private TextView status;
    private TextView recent;
    private boolean updating;

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setPadding(dp(48), dp(32), dp(48), dp(32));
        root.setBackgroundColor(Color.rgb(16, 20, 32));

        TextView title = text("Nuvio FEL + audio", 30, Color.WHITE);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        root.addView(title);
        root.addView(text("Voor de originele Nuvio en Nuvio Arc op de Fire TV Cube 3. "
            + "Wijzigingen gelden bij de volgende start van de app.", 16, Color.rgb(170, 180, 200)));

        status = text("Status ophalen…", 16, Color.rgb(140, 200, 255));
        status.setPadding(0, dp(12), 0, dp(12));
        root.addView(status);

        for (int i = 0; i < FIXES.length; i++) {
            final int index = i;
            LinearLayout row = new LinearLayout(this);
            row.setOrientation(LinearLayout.VERTICAL);
            row.setPadding(dp(20), dp(14), dp(20), dp(14));
            Switch sw = new Switch(this);
            sw.setText(FIXES[i][1]);
            sw.setTextColor(Color.WHITE);
            sw.setTextSize(TypedValue.COMPLEX_UNIT_SP, 20);
            sw.setEnabled(false);
            sw.setBackground(focusBackground());
            sw.setPadding(dp(12), dp(8), dp(12), dp(8));
            sw.setOnCheckedChangeListener(new android.widget.CompoundButton.OnCheckedChangeListener() {
                @Override
                public void onCheckedChanged(android.widget.CompoundButton button, boolean checked) {
                    if (!updating) setFix(index, checked);
                }
            });
            switches[i] = sw;
            row.addView(sw);
            TextView sub = text(FIXES[i][2], 15, Color.rgb(170, 180, 200));
            sub.setPadding(dp(12), dp(4), 0, 0);
            row.addView(sub);
            root.addView(row);
        }

        Button restart = new Button(this);
        restart.setText("Nuvio / Arc nu afsluiten (start daarna opnieuw)");
        restart.setAllCaps(false);
        restart.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                restartApps();
            }
        });
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        lp.topMargin = dp(16);
        root.addView(restart, lp);

        root.addView(text("Laatste meldingen", 20, Color.WHITE));
        recent = text("", 15, Color.rgb(170, 180, 200));
        recent.setPadding(dp(12), dp(4), 0, dp(12));
        root.addView(recent);
        showRecent();

        root.addView(text("Controleren: adb shell logcat -s NuvioFEL NuvioAudioFix dvfelplay", 14, Color.rgb(120, 130, 150)));

        ScrollView scroll = new ScrollView(this);
        scroll.addView(root);
        setContentView(scroll);
        refresh();
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (recent != null) showRecent();
    }

    private void showRecent() {
        String log = getSharedPreferences(StatusReceiver.PREFS, MODE_PRIVATE).getString(StatusReceiver.KEY_LOG, "");
        recent.setText(log.isEmpty() ? "Nog geen meldingen. Speel een film af in Nuvio / Arc." : log);
    }

    @Override
    protected void onDestroy() {
        io.shutdownNow();
        super.onDestroy();
    }

    private void refresh() {
        io.execute(new Runnable() { @Override public void run() {
            final String out = su("if [ -d " + MODULE_DIR + " ]; then echo module; "
                + "[ -e " + MODULE_DIR + "/disable ] && echo moduleoff; "
                + "for f in disable_fel disable_eos disable_buffers disable_dts_sync disable_iec_sync disable_notify; do "
                + "[ -e " + MODULE_DIR + "/$f ] && echo $f; done; fi; "
                + "magisk --sqlite \"SELECT value FROM settings WHERE key='zygisk'\" 2>/dev/null");
            main.post(new Runnable() { @Override public void run() { show(out); } });
        } });
    }

    private void show(String out) {
        if (out == null) {
            status.setText("Geen root-toegang. Sta root toe voor deze app in Magisk en open hem opnieuw.");
            return;
        }
        if (!out.contains("module")) {
            status.setText("De module is niet geïnstalleerd (" + MODULE_DIR + " ontbreekt).");
            return;
        }
        StringBuilder s = new StringBuilder("Module geïnstalleerd");
        if (out.contains("moduleoff")) s.append(" maar uitgeschakeld in Magisk");
        if (out.contains("value=0")) s.append(" · Zygisk staat UIT in Magisk: zet Zygisk aan en herstart");
        else if (out.contains("value=1")) s.append(" · Zygisk aan");
        status.setText(s.toString());
        updating = true;
        for (int i = 0; i < FIXES.length; i++) {
            switches[i].setChecked(!out.contains(FIXES[i][0]));
            switches[i].setEnabled(true);
        }
        updating = false;
        switches[0].requestFocus();
    }

    private void setFix(final int index, final boolean on) {
        final String file = MODULE_DIR + "/" + FIXES[index][0];
        io.execute(new Runnable() { @Override public void run() {
            final String out = su(on ? "rm -f " + file + " && echo ok" : "touch " + file + " && echo ok");
            main.post(new Runnable() { @Override public void run() {
                if (out == null || !out.contains("ok")) {
                    status.setText("Opslaan mislukt (geen root-toegang?).");
                    refresh();
                } else {
                    status.setText(FIXES[index][1] + (on ? " aan" : " uit")
                        + ". Geldt bij de volgende start van Nuvio / Arc.");
                }
            } });
        } });
    }

    private void restartApps() {
        StringBuilder cmd = new StringBuilder();
        for (String app : APPS) cmd.append("am force-stop ").append(app).append("; ");
        cmd.append("echo ok");
        final String command = cmd.toString();
        io.execute(new Runnable() { @Override public void run() {
            final String out = su(command);
            main.post(new Runnable() { @Override public void run() {
                status.setText(out != null && out.contains("ok")
                    ? "Nuvio / Arc afgesloten. Start de app opnieuw om de instellingen te gebruiken."
                    : "Afsluiten mislukt (geen root-toegang?).");
            } });
        } });
    }

    /** Runs a shell command as root; returns its output, or null without root. */
    private static String su(String command) {
        try {
            Process p = new ProcessBuilder("su").redirectErrorStream(true).start();
            try (OutputStream in = p.getOutputStream()) {
                in.write((command + "\nexit\n").getBytes("UTF-8"));
            }
            StringBuilder out = new StringBuilder();
            try (BufferedReader r = new BufferedReader(new InputStreamReader(p.getInputStream(), "UTF-8"))) {
                String line;
                while ((line = r.readLine()) != null) out.append(line).append('\n');
            }
            return p.waitFor() == 0 || out.length() > 0 ? out.toString() : null;
        } catch (Exception e) {
            return null;
        }
    }

    private TextView text(String value, int sp, int color) {
        TextView t = new TextView(this);
        t.setText(value);
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, sp);
        t.setTextColor(color);
        return t;
    }

    private android.graphics.drawable.StateListDrawable focusBackground() {
        android.graphics.drawable.StateListDrawable states = new android.graphics.drawable.StateListDrawable();
        GradientDrawable focused = new GradientDrawable();
        focused.setColor(Color.rgb(40, 60, 100));
        focused.setCornerRadius(dp(10));
        focused.setStroke(dp(2), Color.rgb(90, 170, 255));
        states.addState(new int[]{android.R.attr.state_focused}, focused);
        GradientDrawable normal = new GradientDrawable();
        normal.setColor(Color.rgb(26, 32, 48));
        normal.setCornerRadius(dp(10));
        states.addState(new int[]{}, normal);
        return states;
    }

    private int dp(int value) {
        return (int) TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, value,
            getResources().getDisplayMetrics());
    }
}
