package org.soulbrandt.app;

import android.content.Intent;
import android.net.Uri;
import android.os.Bundle;
import android.os.Environment;
import android.provider.Settings;
import android.system.Os;
import android.util.Log;

import java.io.File;

import org.libsdl.app.SDLActivity;

public class SoulbrandtActivity extends SDLActivity {
    private static final String TAG = "Soulbrandt";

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
        askForAllFilesAccess();
    }

    private void setupEnvironment() {
        try {
            File files = getFilesDir();
            File home = new File(Environment.getExternalStorageDirectory(), "Soulbrandt");
            Os.setenv("DES_ANDROID_FILES", files.getAbsolutePath(), true);
            Os.setenv("DES_ANDROID_HOME", home.getAbsolutePath(), true);
            Os.setenv("PS3_GAME_MODULE", new File(files, "des_game.so").getAbsolutePath(), true);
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
