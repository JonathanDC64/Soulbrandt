package org.soulbrandt.app;

import android.content.Intent;
import android.graphics.Color;
import android.net.Uri;
import android.os.Bundle;
import android.os.Environment;
import android.os.Handler;
import android.os.Looper;
import android.provider.Settings;
import android.system.Os;
import android.util.Log;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.ViewGroup;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.TextView;

import java.io.File;

import org.libsdl.app.SDLActivity;

public class GameActivity extends SDLActivity {
    private static final String TAG = "GameActivity";

    // SDL3 is linked static inside libmain.so, so only that library is loaded.
    @Override
    protected String[] getLibraries() {
        return new String[] { "main" };
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        // The environment must be set before super.onCreate: that is where SDL loads libmain.so
        // and starts the native thread.
        setupEnvironment();
        super.onCreate(savedInstanceState);
        showPreparing();
        askForAllFilesAccess();
    }

    @Override
    protected void onDestroy() {
        mPoll.removeCallbacksAndMessages(null);
        super.onDestroy();
    }

    // ---- The progress screen ------------------------------------------------------------------------------------
    // While the start prepares the game (its shaders, then its graphics pipelines, which the game waits for), a screen
    // over the game's says how far it is, in place of a black screen. The native side (des_prework.cpp) gives
    // "<permille>\t<line>", or null once the game can be played.

    private static native String nativeStartStatus();

    private final Handler mPoll = new Handler(Looper.getMainLooper());
    private LinearLayout mPrep;
    private ProgressBar mPrepBar;
    private TextView mPrepLine;

    private int dp(float v) {
        return (int) TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, v, getResources().getDisplayMetrics());
    }

    private TextView text(String s, float sp, int color) {
        TextView t = new TextView(this);
        t.setText(s);
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, sp);
        t.setTextColor(color);
        t.setGravity(Gravity.CENTER);
        return t;
    }

    private void showPreparing() {
        if (mBrokenLibraries || mLayout == null) {
            return;   // (SDL has shown its own error)
        }
        mPrep = new LinearLayout(this);
        mPrep.setOrientation(LinearLayout.VERTICAL);
        mPrep.setGravity(Gravity.CENTER);
        mPrep.setBackgroundColor(Color.BLACK);
        mPrep.addView(text("Preparing the game", 22, Color.WHITE));
        mPrepBar = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        mPrepBar.setMax(1000);
        mPrepBar.setIndeterminate(true);
        LinearLayout.LayoutParams bar = new LinearLayout.LayoutParams(dp(420), ViewGroup.LayoutParams.WRAP_CONTENT);
        bar.topMargin = dp(20);
        bar.bottomMargin = dp(12);
        mPrep.addView(mPrepBar, bar);
        mPrepLine = text("Starting", 15, Color.LTGRAY);
        mPrep.addView(mPrepLine);
        TextView note = text("The first start takes a minute or two. Later starts take a few seconds.", 13, Color.GRAY);
        note.setPadding(0, dp(24), 0, 0);
        mPrep.addView(note);
        mLayout.addView(mPrep, new ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT));
        mPoll.post(this::pollPreparing);
    }

    private void pollPreparing() {
        if (mPrep == null) {
            return;
        }
        String s;
        try {
            s = nativeStartStatus();
        } catch (Throwable t) {
            Log.e(TAG, "progress screen: " + t);
            s = null;   // (no way to tell how far the start is: the game's own screen shows)
        }
        if (s == null) {
            mLayout.removeView(mPrep);
            mPrep = null;
            return;
        }
        int tab = s.indexOf('\t');
        int permille = -1;
        try {
            permille = Integer.parseInt(tab < 0 ? s : s.substring(0, tab));
        } catch (NumberFormatException e) {
            // (a line only)
        }
        mPrepBar.setIndeterminate(permille < 0);
        if (permille >= 0) {
            mPrepBar.setProgress(permille);
        }
        mPrepLine.setText(tab < 0 ? "" : s.substring(tab + 1));
        mPoll.postDelayed(this::pollPreparing, 200);
    }

    private void setupEnvironment() {
        try {
            File files = getFilesDir();
            File home = new File(Environment.getExternalStorageDirectory(), "Soulbrandt");   // (the fixed folder name)
            Os.setenv("DES_ANDROID_FILES", files.getAbsolutePath(), true);
            Os.setenv("DES_ANDROID_HOME", home.getAbsolutePath(), true);
            Os.setenv("PS3_GAME_MODULE", new File(files, "des_game.so").getAbsolutePath(), true);
            // (the menus' settings.ini, logs and problem reports: the same visible folder)
            Os.setenv("DES_DATA_DIR", home.getAbsolutePath(), false);
            Log.i(TAG, "DES_ANDROID_FILES=" + files + " DES_ANDROID_HOME=" + home);
            // (The native side reads the developer knobs in <home>/knobs.txt: plat_android.c.)
        } catch (Exception e) {
            Log.e(TAG, "environment setup failed: " + e);
        }
    }

    private void askForAllFilesAccess() {
        if (Environment.isExternalStorageManager()) {
            return;
        }
        try {
            startActivity(new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
                    Uri.parse("package:" + getPackageName())));
        } catch (Exception e) {
            Log.e(TAG, "all-files access screen failed: " + e);
        }
    }
}
