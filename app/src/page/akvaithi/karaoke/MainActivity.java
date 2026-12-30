package page.akvaithi.karaoke;

import android.app.Activity;
import android.content.ActivityNotFoundException;
import android.content.Intent;
import android.media.tv.*;
import android.os.Bundle;
import android.view.Gravity;
import android.widget.TextView;

/** Opens the TV input the karaoke box is on. The box notices and does the rest. */
public class MainActivity extends Activity {
    @Override protected void onCreate(Bundle b) {
        super.onCreate(b);
        TextView t = new TextView(this); t.setGravity(Gravity.CENTER); t.setTextSize(24); t.setBackgroundColor(0xFF17131F); t.setTextColor(0xFFF4EFE6); t.setText("Opening Karaoke"); setContentView(t);
        String id = find();
        try {
            if (id == null) throw new ActivityNotFoundException();
            startActivity(new Intent(Intent.ACTION_VIEW, TvContract.buildChannelUriForPassthroughInput(id)));
        } catch (ActivityNotFoundException | SecurityException e) {
            t.setText("The karaoke box isn’t answering.\nCheck that the soundbar is on and the box has power.");
        }
    }

    /** The input named Karaoke, else the HDMI input something is plugged in to behind the soundbar. */
    private String find() {
        TvInputManager m = getSystemService(TvInputManager.class); String on = null;
        for (TvInputInfo i : m.getTvInputList()) {
            if (i.getType() != TvInputInfo.TYPE_HDMI) continue;
            if ("Karaoke".contentEquals(String.valueOf(i.loadLabel(this)))) return i.getId();
            if (m.getInputState(i.getId()) != TvInputManager.INPUT_STATE_DISCONNECTED && (on == null || i.getId().endsWith("HW3"))) on = i.getId();
        }
        return on;
    }
}
