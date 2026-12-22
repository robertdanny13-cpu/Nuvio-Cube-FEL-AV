package nl.robertdanny.nuviocubeaudiofix;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.view.Gravity;
import android.widget.Toast;

import java.text.SimpleDateFormat;
import java.util.Date;
import java.util.Locale;

/** Shows a status message from the module as a short toast and keeps the last few for the main screen. */
public class StatusReceiver extends BroadcastReceiver {
    static final String PREFS = "status";
    static final String KEY_LOG = "log";
    private static final int KEEP = 8;

    @Override
    public void onReceive(Context context, Intent intent) {
        String text = intent.getStringExtra("text");
        if (text == null || text.isEmpty()) return;
        Toast toast = Toast.makeText(context.getApplicationContext(), "Nuvio FEL + audio: " + text, Toast.LENGTH_LONG);
        toast.setGravity(Gravity.TOP | Gravity.END, 48, 48);
        toast.show();

        SharedPreferences prefs = context.getSharedPreferences(PREFS, Context.MODE_PRIVATE);
        String time = new SimpleDateFormat("dd-MM HH:mm:ss", Locale.getDefault()).format(new Date());
        String source = intent.getStringExtra("source");
        String line = time + "  " + text + (source != null && !source.isEmpty() ? "  (" + source + ")" : "");
        String[] old = prefs.getString(KEY_LOG, "").split("\n");
        StringBuilder log = new StringBuilder(line);
        int kept = 1;
        for (String l : old) {
            if (l.isEmpty() || kept >= KEEP) continue;
            log.append('\n').append(l);
            kept++;
        }
        prefs.edit().putString(KEY_LOG, log.toString()).apply();
    }
}
