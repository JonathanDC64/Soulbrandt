package org.soulbrandt.app;

import android.app.ActivityManager;
import android.app.ApplicationExitInfo;
import android.content.Context;
import android.content.Intent;
import android.graphics.Color;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.os.Handler;
import android.os.Looper;
import android.os.VibrationEffect;
import android.os.Vibrator;
import android.os.VibratorManager;
import android.provider.Settings;
import android.system.Os;
import android.util.Log;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.TextView;

import java.io.BufferedInputStream;
import java.io.BufferedOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.time.Instant;
import java.util.List;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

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
        noteLastExit();   // (before the native side starts: it looks for the note at its start)
        String[] problem = moduleProblem(getFilesDir());
        if (problem != null) {
            // Nothing of the game's starts: the notice says why. finish() before super.onCreate, which SDL needs
            // called, so SDL starts no native thread; then this process ends (onDestroy), as SDL runs only once in
            // a process. The notice has a process of its own (the manifest).
            mRefused = true;
            startActivity(new Intent(this, NoticeActivity.class)
                    .putExtra(NoticeActivity.EXTRA_TITLE, problem[0])
                    .putExtra(NoticeActivity.EXTRA_TEXT, problem[1]));
            askForAllFilesAccess();   // (without it the copied files cannot be read: the same notice again)
            finish();
            super.onCreate(savedInstanceState);
            return;
        }
        VibratorManager vibrators = (VibratorManager) getSystemService(Context.VIBRATOR_MANAGER_SERVICE);
        sVibrator = vibrators != null ? vibrators.getDefaultVibrator() : null;
        super.onCreate(savedInstanceState);
        showPreparing();
        askForAllFilesAccess();
    }

    private boolean mRefused;   // (a module that does not fit: moduleProblem)

    @Override
    protected void onDestroy() {
        mPoll.removeCallbacksAndMessages(null);
        super.onDestroy();
        if (mRefused) {
            android.os.Process.killProcess(android.os.Process.myPid());
        }
    }

    // ---- The touch controls' buzz ---------------------------------------------------------------------------------

    private static volatile Vibrator sVibrator;

    /** A short buzz, ms long, for a touch control's press (touch_controls.cpp, through JNI). Any thread. */
    @SuppressWarnings("unused")
    public static void buzz(int ms) {
        final Vibrator v = sVibrator;
        if (v == null || !v.hasVibrator()) return;
        v.vibrate(VibrationEffect.createOneShot(ms, VibrationEffect.DEFAULT_AMPLITUDE));
    }

    // ---- Starting again ---------------------------------------------------------------------------------------------

    /** The game again in a new process (crash_report_posix.cpp's start_again, through JNI, before this one closes):
     *  RestartActivity waits for this process to end, then starts the game. False when it could not be asked. */
    @SuppressWarnings("unused")
    public static boolean restart() {
        final SDLActivity activity = mSingleton;
        if (activity == null) {
            return false;
        }
        try {
            Intent i = new Intent(activity, RestartActivity.class);
            i.putExtra(RestartActivity.EXTRA_PID, android.os.Process.myPid());
            final String session = android.system.Os.getenv("RL_SESSION");   // (RecompLauncher's channel goes on, docs/206)
            if (session != null && !session.isEmpty()) {
                i.putExtra("RL_SESSION", session);
            }
            i.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_NO_ANIMATION);
            activity.startActivity(i);
            return true;
        } catch (Exception e) {
            Log.e(TAG, "the restart could not be asked for: " + e);
            return false;
        }
    }

    // ---- The progress screen ------------------------------------------------------------------------------------
    // While the start prepares the game (its shaders, then its graphics pipelines, which the game waits for), a screen
    // over the game's says how far it is, in place of a black screen. The native side (des_prework.cpp) gives
    // "<permille>\t<line>", or null once the game can be played.

    private static native String nativeStartStatus();

    private final Handler mPoll = new Handler(Looper.getMainLooper());
    private LinearLayout mPrep;
    private ProgressBar mPrepBar;
    private TextView mPrepTitle;
    private TextView mPrepLine;
    private TextView mPrepNote;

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
        mPrepTitle = text("Preparing the game", 22, Color.WHITE);
        mPrep.addView(mPrepTitle);
        mPrepBar = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        mPrepBar.setMax(1000);
        mPrepBar.setIndeterminate(true);
        LinearLayout.LayoutParams bar = new LinearLayout.LayoutParams(dp(420), ViewGroup.LayoutParams.WRAP_CONTENT);
        bar.topMargin = dp(20);
        bar.bottomMargin = dp(12);
        mPrep.addView(mPrepBar, bar);
        mPrepLine = text("Starting", 15, Color.LTGRAY);
        mPrep.addView(mPrepLine);
        mPrepNote = text("The first start takes a minute or two. Later starts take a few seconds.", 13, Color.GRAY);
        mPrepNote.setPadding(0, dp(24), 0, 0);
        mPrep.addView(mPrepNote);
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
        if (permille == -2) {   // the renderer could not start (nativeStartStatus): say so and why, and stay
            mPrepTitle.setText("The game could not start its graphics");
            mPrepBar.setVisibility(View.GONE);
            mPrepLine.setText(tab < 0 ? "" : s.substring(tab + 1));
            mPrepNote.setText("This device's graphics may not run the game. Close the app to leave.");
            Log.w(TAG, "the graphics could not start: " + mPrepLine.getText());
            return;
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
            takeInSent(files);
            // RecompLauncher's achievements (docs/206): it opens the game with its channel, "tcp:<port>:<key>", as a
            // string extra. The native side reads it as RL_SESSION.
            final String session = getIntent() != null ? getIntent().getStringExtra("RL_SESSION") : null;
            if (session != null && !session.isEmpty()) {
                Os.setenv("RL_SESSION", session, true);
            }
            Log.i(TAG, "DES_ANDROID_FILES=" + files + " DES_ANDROID_HOME=" + home);
            // (The native side reads the developer knobs in <home>/knobs.txt: plat_android.c.)
        } catch (Exception e) {
            Log.e(TAG, "environment setup failed: " + e);
        }
    }

    // ---- What the PC sent ---------------------------------------------------------------------------------------
    // The PC's "Install on my Android device" (android_send.cpp, docs/203 section 7) puts the module, its pipeline
    // lists, setup's prepared copies and the game in the sent folder (below). The module and the lists are copied into
    // the app's own folder (a library loads only from there) when they differ in size or time; the game and the copies
    // are read in place. The shader pack is one file, spv.zip: it is unpacked into the app's own folder (spv-seed) when
    // it changes, and PS3_SPV_SEED names that folder (the runtime copies the files its device uses into its cache). A
    // developer's knobs.txt, read later on the native side, still names other folders.

    private static void takeInSent(File files) throws Exception {
        File sent = new File(Environment.getExternalStorageDirectory(), "Soulbrandt-Android");   // (the fixed folder name)
        if (!sent.isDirectory()) {
            return;
        }
        try {
            copyIfNew(new File(sent, "des_game.so"), new File(files, "des_game.so"), true);
            File sentStamp = new File(sent, "des_game.stamp");
            if (sentStamp.isFile()) {
                copyIfNew(sentStamp, new File(files, "des_game.stamp"), false);
            } else if (new File(sent, "des_game.so").isFile()) {
                new File(files, "des_game.stamp").delete();   // (a module sent without its stamp: not known to fit)
            }
            File[] lists = new File(sent, "pso_index").listFiles((dir, name) -> name.endsWith(".tsv"));
            if (lists != null && lists.length > 0) {
                File into = new File(files, "setup/port/data/pso_index");
                into.mkdirs();
                for (File f : lists) {
                    copyIfNew(f, new File(into, f.getName()), false);
                }
            }
        } catch (Throwable t) {
            Log.e(TAG, "taking in the sent files failed: " + t);
        }
        File game = new File(sent, "game");
        File inputs = new File(sent, "inputs");
        if (new File(game, "PS3_GAME").isDirectory() && inputs.isDirectory()) {
            Os.setenv("PS3_VFS_ROOT", game.getAbsolutePath(), false);
            Os.setenv("PS3_EDAT_PLAIN", inputs.getAbsolutePath(), false);
            Os.setenv("DES_ANDROID_ELF", new File(inputs, "PS3_GAME/USRDIR/EBOOT.elf").getAbsolutePath(), false);
        }
        unpackShaderPack(new File(sent, "spv.zip"), files);
        File seed = new File(files, "spv-seed");
        if (seed.isDirectory()) {
            Os.setenv("PS3_SPV_SEED", seed.getAbsolutePath(), false);
        }
    }

    // spv.zip into <files>/spv-seed, unless the stamp holds the zip's size and time and the folder is there. Only plain
    // *.spv names are written. A failure leaves no seed: the phone then prepares its shaders itself.
    private static void unpackShaderPack(File zip, File files) {
        File seed = new File(files, "spv-seed");
        File part = new File(files, "spv-seed.part");
        File stampFile = new File(files, "spv-seed.stamp");
        if (!zip.isFile()) {
            return;
        }
        String stamp = zip.length() + " " + zip.lastModified();
        try {
            if (seed.isDirectory() && stampFile.isFile()
                    && stamp.equals(new String(Files.readAllBytes(stampFile.toPath()), StandardCharsets.UTF_8).trim())) {
                return;
            }
        } catch (Throwable t) {
            // (unreadable stamp: unpack again)
        }
        long t0 = System.currentTimeMillis();
        try {
            deleteTree(part);
            if (!part.mkdirs()) {
                throw new IOException("could not make " + part);
            }
            int n = 0;
            int skipped = 0;
            byte[] buf = new byte[65536];
            try (ZipInputStream in = new ZipInputStream(new BufferedInputStream(new FileInputStream(zip), 65536))) {
                ZipEntry e;
                while ((e = in.getNextEntry()) != null) {
                    String name = e.getName();
                    if (e.isDirectory() || !name.endsWith(".spv") || name.indexOf('/') >= 0 || name.indexOf('\\') >= 0
                            || name.contains("..")) {
                        skipped++;
                        continue;
                    }
                    File to = new File(part, name);
                    try (OutputStream out = new BufferedOutputStream(new FileOutputStream(to), 65536)) {
                        int r;
                        while ((r = in.read(buf)) > 0) {
                            out.write(buf, 0, r);
                        }
                    }
                    n++;
                }
            }
            if (skipped > 0) {
                Log.w(TAG, "the shader pack: skipped " + skipped + " entries that are not plain .spv names");
            }
            deleteTree(seed);
            if (!part.renameTo(seed)) {
                throw new IOException("could not rename " + part + " to " + seed);
            }
            Files.write(stampFile.toPath(), stamp.getBytes(StandardCharsets.UTF_8));
            Log.i(TAG, "unpacked the shader pack: " + n + " files in " + (System.currentTimeMillis() - t0) + " ms");
        } catch (Throwable t) {
            Log.e(TAG, "unpacking the shader pack failed: " + t);
            deleteTree(part);
        }
    }

    private static void deleteTree(File f) {
        File[] kids = f.listFiles();
        if (kids != null) {
            for (File k : kids) {
                deleteTree(k);
            }
        }
        f.delete();
    }

    // `from` into `to` by way of a .part file, when `to` is missing or differs in size or time; then read-only for a
    // library.
    private static void copyIfNew(File from, File to, boolean readOnly) throws Exception {
        if (!from.isFile()) {
            return;
        }
        if (to.isFile() && to.length() == from.length() && to.lastModified() == from.lastModified()) {
            return;
        }
        File part = new File(to.getPath() + ".part");
        Files.copy(from.toPath(), part.toPath(), StandardCopyOption.REPLACE_EXISTING);
        part.setLastModified(from.lastModified());
        Files.move(part.toPath(), to.toPath(), StandardCopyOption.REPLACE_EXISTING, StandardCopyOption.ATOMIC_MOVE);
        if (readOnly) {
            to.setWritable(false, false);
        }
        Log.i(TAG, "took in " + from + " (" + from.length() + " bytes)");
    }

    // ---- The game module's stamp --------------------------------------------------------------------------------
    // The PC builds the game module from the same scripts and sources as this app, and writes their stamp beside it
    // (des_game.stamp; module_stamp.py, docs/203 s10). The APK holds its own (assets/module_stamp). A module from
    // another version would start and then fail in odd ways, so the app runs none whose stamp is missing or differs.
    // No module at all: the usual start.

    /** Why the module in the app's folder does not fit this app, as a title and a text; null when it fits. */
    private String[] moduleProblem(File files) {
        if (!new File(files, "des_game.so").isFile()) {
            return null;
        }
        String want;
        try (InputStream in = getAssets().open("module_stamp")) {
            byte[] buf = new byte[128];
            int n = 0;
            int r;
            while (n < buf.length && (r = in.read(buf, n, buf.length - n)) > 0) {
                n += r;
            }
            want = new String(buf, 0, n, StandardCharsets.US_ASCII).trim();
        } catch (Exception e) {
            Log.w(TAG, "the APK has no module stamp: the module is not checked");
            return null;
        }
        String have = null;
        try {
            have = new String(Files.readAllBytes(new File(files, "des_game.stamp").toPath()), StandardCharsets.US_ASCII)
                    .trim();
        } catch (Exception e) {
            // (no stamp: a module from before stamps, or one sent without it)
        }
        if (want.equals(have)) {
            return null;
        }
        Log.w(TAG, "module stamp " + have + " is not this app's " + want + ": the game does not start");
        String name = getApplicationInfo().loadLabel(getPackageManager()).toString();   // (PRODUCT_NAME's: build_apk.py)
        return new String[] {
            "The game files need copying again",
            "The game files on this device were made for another version of " + name + ". Connect this device to "
                    + "your PC, open " + name + " there and copy the game files to it again.",
        };
    }

    // ---- Why the last run ended ---------------------------------------------------------------------------------
    // A phone shows no crash dialog from a second program. Android 11 and later keep why each process ended: when the
    // newest one ended in a crash, the low-memory killer or the like, this writes it to the data folder's reports/
    // last-exit.txt (and a native crash's trace to last-exit-trace.bin), and the menus (last_exit.cpp) tell the player
    // at the start. Handed over in files, not setenv: native code does not see Java's environment under the emulator.

    private static String exitWord(int reason) {
        switch (reason) {
            case ApplicationExitInfo.REASON_CRASH:
                return "crash";
            case ApplicationExitInfo.REASON_CRASH_NATIVE:
                return "native crash";
            case ApplicationExitInfo.REASON_LOW_MEMORY:
                return "low memory";
            case ApplicationExitInfo.REASON_ANR:
                return "not responding";
            case ApplicationExitInfo.REASON_EXCESSIVE_RESOURCE_USAGE:
                return "too many resources";
            case ApplicationExitInfo.REASON_INITIALIZATION_FAILURE:
                return "failed to start";
            default:
                return null;   // (swiped away, the game's own exit, a system restart: not a problem to report)
        }
    }

    private static long readLong(File f) {
        try {
            return Long.parseLong(new String(Files.readAllBytes(f.toPath()), StandardCharsets.UTF_8).trim());
        } catch (Exception e) {
            return 0;
        }
    }

    private void noteLastExit() {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.R) {
            return;
        }
        try {
            if (!Environment.isExternalStorageManager()) {
                return;   // (the visible folder cannot be written yet: the next start)
            }
            ActivityManager am = (ActivityManager) getSystemService(Context.ACTIVITY_SERVICE);
            List<ApplicationExitInfo> list = am.getHistoricalProcessExitReasons(getPackageName(), 0, 1);
            if (list == null || list.isEmpty()) {
                return;
            }
            ApplicationExitInfo info = list.get(0);
            long stamp = info.getTimestamp();
            File handled = new File(getFilesDir(), "last-exit-handled.txt");
            if (stamp <= readLong(handled)) {
                return;
            }
            String word = exitWord(info.getReason());
            if (info.getReason() == ApplicationExitInfo.REASON_LOW_MEMORY
                    && info.getImportance() > ActivityManager.RunningAppProcessInfo.IMPORTANCE_VISIBLE) {
                word = null;   // (closed for memory while in the background, the player in another app: no crash)
            }
            if (word != null) {
                File reports = new File(new File(Environment.getExternalStorageDirectory(), "Soulbrandt"), "reports");   // (the fixed folder name)
                reports.mkdirs();
                String description = info.getDescription();
                String text = "reason: " + word + "\n"
                        + "description: " + (description == null ? "" : description.replace('\n', ' ')) + "\n"
                        + "timestamp: " + stamp + "\n"
                        + "time: " + Instant.ofEpochMilli(stamp) + "\n"
                        + "pid: " + info.getPid() + "\n"
                        + "pss_kb: " + info.getPss() + "\n"
                        + "rss_kb: " + info.getRss() + "\n"
                        + "status: " + info.getStatus() + "\n"
                        + "importance: " + info.getImportance() + "\n";
                Files.write(new File(reports, "last-exit.txt").toPath(), text.getBytes(StandardCharsets.UTF_8));
                File trace = new File(reports, "last-exit-trace.bin");
                InputStream in = info.getReason() == ApplicationExitInfo.REASON_CRASH_NATIVE
                        ? info.getTraceInputStream() : null;
                if (in != null) {
                    try (InputStream src = in) {
                        Files.copy(src, trace.toPath(), StandardCopyOption.REPLACE_EXISTING);
                    }
                } else {
                    trace.delete();   // (one left from an exit nobody handled: not this one's)
                }
                Log.i(TAG, "the last run ended: " + word);
            }
            Files.write(handled.toPath(), Long.toString(stamp).getBytes(StandardCharsets.UTF_8));
        } catch (Throwable t) {
            Log.e(TAG, "last exit note failed: " + t);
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
