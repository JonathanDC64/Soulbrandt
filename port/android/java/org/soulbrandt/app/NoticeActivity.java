package org.soulbrandt.app;

import android.app.Activity;
import android.graphics.Color;
import android.os.Bundle;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.TextView;

// Why the game cannot start, and what to do about it, with a button that closes the app (GameActivity.moduleProblem:
// a game module that does not fit this app, docs/203 s10). An activity of its own, so nothing of the game's starts;
// its title and text come with the intent.
public class NoticeActivity extends Activity {
    static final String EXTRA_TITLE = "title";
    static final String EXTRA_TEXT = "text";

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

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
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
        Button close = new Button(this);
        close.setText("Close");
        close.setMinWidth(dp(200));
        close.setOnClickListener(v -> close());
        box.addView(close, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));
        setContentView(box);
        // Focused even in touch mode, so a controller's first A (or Enter) presses it: without, Android spends that
        // press on leaving touch mode. A tap still presses it at once, as it has the focus already.
        close.setFocusableInTouchMode(true);
        close.requestFocus();
    }

    @Override
    public void onBackPressed() {
        close();
    }

    // (The game's process has ended already: GameActivity.onDestroy. The next start is a fresh one.)
    private void close() {
        finishAndRemoveTask();
    }
}
