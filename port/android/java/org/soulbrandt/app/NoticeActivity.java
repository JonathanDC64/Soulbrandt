package org.soulbrandt.app;

import android.app.Activity;
import android.content.Intent;
import android.graphics.Color;
import android.net.Uri;
import android.os.Bundle;
import android.os.Environment;
import android.provider.Settings;
import android.util.Log;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.TextView;

// Why the game cannot start and what to do about it, in place of the game (GameActivity.startProblem: the first start
// before the files are copied or the file access is on, a module that does not fit this app; docs/203 s10, s11). An
// activity of its own, so nothing of the game's starts; its title, text and button come with the intent. The button:
// "Allow access" opens Android's All files access switch for the app, and the game starts by itself once it is on;
// "Try again" starts the game, after the player copied what was missing. Close ends the app.
public class NoticeActivity extends Activity {
    private static final String TAG = "NoticeActivity";
    static final String EXTRA_TITLE = "title";
    static final String EXTRA_TEXT = "text";
    static final String EXTRA_ACTION = "action";
    static final String ACTION_ACCESS = "access";
    static final String ACTION_RETRY = "retry";

    private String mAction;
    private boolean mStarting;

    private int dp(float v) {
        return (int) TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, v, getResources().getDisplayMetrics());
    }

    private TextView text(String s, float sp, int color) {
        TextView t = new TextView(this);
        t.setText(s != null ? s : "");
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, sp);
        t.setTextColor(color);
        t.setGravity(Gravity.CENTER);
        return t;
    }

    private Button button(String label, View.OnClickListener onClick) {
        Button b = new Button(this);
        b.setText(label);
        b.setMinWidth(dp(200));
        b.setOnClickListener(onClick);
        // Focusable even in touch mode, so a controller's first A (or Enter) presses the focused one: without, Android
        // spends that press on leaving touch mode. A tap still presses at once.
        b.setFocusableInTouchMode(true);
        return b;
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        mAction = getIntent().getStringExtra(EXTRA_ACTION);
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setGravity(Gravity.CENTER);
        box.setBackgroundColor(Color.BLACK);
        box.setPadding(dp(32), dp(32), dp(32), dp(32));
        box.addView(text(getIntent().getStringExtra(EXTRA_TITLE), 22, Color.WHITE));
        TextView body = text(getIntent().getStringExtra(EXTRA_TEXT), 15, Color.LTGRAY);
        body.setMaxWidth(dp(560));
        LinearLayout.LayoutParams around = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT,
                ViewGroup.LayoutParams.WRAP_CONTENT);
        around.topMargin = dp(16);
        around.bottomMargin = dp(24);
        box.addView(body, around);
        LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER);
        Button first = null;
        if (ACTION_ACCESS.equals(mAction)) {
            first = button("Allow access", v -> openAccess());
        } else if (ACTION_RETRY.equals(mAction)) {
            first = button("Try again", v -> startGame());
        }
        Button close = button("Close", v -> close());
        LinearLayout.LayoutParams second = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT,
                ViewGroup.LayoutParams.WRAP_CONTENT);
        if (first != null) {
            row.addView(first);
            second.leftMargin = dp(16);
        }
        row.addView(close, second);
        box.addView(row);
        setContentView(box);
        (first != null ? first : close).requestFocus();
    }

    @Override
    protected void onResume() {
        super.onResume();
        // Back from Android's switch with the access on: the game starts, with no second tap.
        if (ACTION_ACCESS.equals(mAction) && Environment.isExternalStorageManager()) {
            startGame();
        }
    }

    @Override
    public void onBackPressed() {
        close();
    }

    // Android's All files access switch for this app; on a phone without that screen, the list of apps with the
    // switch, then the app's own settings.
    private void openAccess() {
        Uri app = Uri.parse("package:" + getPackageName());
        Intent[] screens = {
            new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION, app),
            new Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION),
            new Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS, app),
        };
        for (Intent screen : screens) {
            try {
                startActivity(screen);
                return;
            } catch (Exception e) {
                Log.w(TAG, "no screen for " + screen.getAction() + ": " + e);
            }
        }
    }

    // The game in a new process: RestartActivity waits for the refused one to end (GameActivity.onDestroy), then
    // starts it, RecompLauncher's channel with it (docs/206). The game checks again: the notice again when something
    // is still missing.
    private void startGame() {
        if (mStarting) {
            return;
        }
        mStarting = true;
        Intent again = new Intent(this, RestartActivity.class)
                .putExtra(RestartActivity.EXTRA_PID, getIntent().getIntExtra(RestartActivity.EXTRA_PID, -1));
        String session = getIntent().getStringExtra("RL_SESSION");
        if (session != null && !session.isEmpty()) {
            again.putExtra("RL_SESSION", session);
        }
        again.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_NO_ANIMATION);
        try {
            startActivity(again);
        } catch (Exception e) {
            Log.e(TAG, "the game could not start again: " + e);
            mStarting = false;
            return;
        }
        // (finish, not finishAndRemoveTask: the RestartActivity just started is in this task and would go with it.
        // It starts the game with CLEAR_TASK, which leaves the game alone in the task.)
        finish();
    }

    // (The game's process has ended already: GameActivity.onDestroy. The next start is a fresh one.)
    private void close() {
        finishAndRemoveTask();
    }
}
