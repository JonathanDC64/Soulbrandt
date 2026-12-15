package org.soulbrandt.app;

import android.app.Activity;
import android.content.Intent;
import android.os.Bundle;
import android.os.Process;
import android.os.SystemClock;
import android.util.Log;

import java.io.File;

// The game started again (GameActivity.restart): an app cannot start its own program again, so this activity, in a
// process of its own (the manifest's ":restart") and with no window to see, waits for the game's process to end, then
// starts the game in a new one and ends. What the new start sets is in <files>/start.env (plat_android.c).
public class RestartActivity extends Activity {
    private static final String TAG = "RestartActivity";
    static final String EXTRA_PID = "pid";
    private static final long WAIT_MS = 15000;   // the game saves and closes in well under a second
    private String mSession;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        final int pid = getIntent().getIntExtra(EXTRA_PID, -1);
        mSession = getIntent().getStringExtra("RL_SESSION");   // (RecompLauncher's channel, docs/206)
        new Thread(() -> {
            final File proc = new File("/proc/" + pid);
            final long end = SystemClock.uptimeMillis() + WAIT_MS;
            while (pid > 0 && proc.exists() && SystemClock.uptimeMillis() < end) {
                SystemClock.sleep(50);
            }
            if (pid > 0 && proc.exists()) {
                Log.w(TAG, "the game's process " + pid + " did not end in " + WAIT_MS + " ms: ended now");
                Process.killProcess(pid);
                SystemClock.sleep(500);
            }
            runOnUiThread(this::startGame);
        }, "restart").start();
    }

    private void startGame() {
        Intent start = new Intent(this, GameActivity.class);
        start.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TASK);
        if (mSession != null && !mSession.isEmpty()) {
            start.putExtra("RL_SESSION", mSession);
        }
        try {
            startActivity(start);
            Log.i(TAG, "the game starts again");
        } catch (Exception e) {
            Log.e(TAG, "the game could not start again: " + e);
        }
        finish();
        overridePendingTransition(0, 0);
        Process.killProcess(Process.myPid());   // (this process has nothing else to do)
    }
}
