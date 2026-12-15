package org.soulbrandt.app;

import android.app.ActivityManager;
import android.app.ApplicationExitInfo;
import android.content.Context;
import android.content.Intent;
import android.graphics.Color;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.os.Handler;
import android.os.Looper;
import android.os.VibrationEffect;
import android.os.Vibrator;
import android.os.VibratorManager;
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
import java.io.RandomAccessFile;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.time.Instant;
import java.util.ArrayList;
import java.util.Arrays;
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
        String[] problem = startProblem(getFilesDir());
        if (problem != null) {
            // Nothing of the game's starts: the notice says why and what to do. finish() before super.onCreate, which
            // SDL needs called, so SDL starts no native thread; then this process ends (onDestroy), as SDL runs only
            // once in a process. The notice has a process of its own (the manifest); it starts the game again in a
            // new one once this one has ended (RestartActivity).
            mRefused = true;
            Intent notice = new Intent(this, NoticeActivity.class)
                    .putExtra(NoticeActivity.EXTRA_TITLE, problem[0])
                    .putExtra(NoticeActivity.EXTRA_TEXT, problem[1])
                    .putExtra(NoticeActivity.EXTRA_ACTION, problem[2])
                    .putExtra(RestartActivity.EXTRA_PID, android.os.Process.myPid());
            final String session = getIntent() != null ? getIntent().getStringExtra("RL_SESSION") : null;
            if (session != null && !session.isEmpty()) {
                notice.putExtra("RL_SESSION", session);   // (RecompLauncher's channel goes on, docs/206)
            }
            startActivity(notice);
            finish();
            super.onCreate(savedInstanceState);
            return;
        }
        VibratorManager vibrators = (VibratorManager) getSystemService(Context.VIBRATOR_MANAGER_SERVICE);
        sVibrator = vibrators != null ? vibrators.getDefaultVibrator() : null;
        super.onCreate(savedInstanceState);
        showPreparing();
    }

    private boolean mRefused;   // (the start cannot go on: startProblem)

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
            File home = homeFolder();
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
    // The sent folder (below) is the PC's folder for the phone, which the player copies into the phone's main storage
    // (setup's android step, the PC's Prepare for Android, docs/203 s11), or what the developer scripts push there with
    // adb (tools/android/): the module, its pipeline lists, setup's prepared copies (inputs) and the game, which is the
    // pack setup wrote (game-1.pack ... game-N.pack, docs/203 s12: PS3_VFS_ROOT names game-1.pack and the runtime reads
    // the game from the parts as it is), or a game folder the player copied in under any name (gameFolders; the pack
    // wins when both are there). The module and the lists are copied into the app's own folder
    // (a library loads only from there) when they differ in size or time; the game and the copies are read in place.
    // The shader pack is one file, spv.zip: it is unpacked into the app's own folder (spv-seed) when it changes, and
    // PS3_SPV_SEED names that folder (the runtime copies the files its device uses into its cache). A developer's
    // knobs.txt, read later on the native side, still names other folders.

    static final String SENT = "Soulbrandt-Android";   // (the fixed folder name)

    private static File sentFolder() {
        return new File(Environment.getExternalStorageDirectory(), SENT);
    }

    /** The data folder (settings, logs, problem reports, a developer's knobs.txt). */
    private static File homeFolder() {
        return new File(Environment.getExternalStorageDirectory(), "Soulbrandt");   // (the fixed folder name)
    }

    /** The game folders in the sent folder: each folder in it that holds PS3_GAME/PARAM.SFO, whatever its name (the
     *  player copies theirs in as it is named; the PC's send names it "game"), and the sent folder itself when the
     *  player copied the game folder's contents straight into it. */
    static List<File> gameFolders(File sent) {
        List<File> found = new ArrayList<>();
        if (isGameFolder(sent)) {
            found.add(sent);
        }
        File[] kids = sent.listFiles(File::isDirectory);
        if (kids != null) {
            Arrays.sort(kids);
            for (File k : kids) {
                if (!k.getName().equals("inputs") && !k.getName().equals("pso_index") && isGameFolder(k)) {
                    found.add(k);
                }
            }
        }
        return found;
    }

    private static boolean isGameFolder(File f) {
        return new File(f, "PS3_GAME/PARAM.SFO").isFile();
    }

    static final int PACK_NONE = 0, PACK_OK = 1, PACK_BROKEN = 2;
    private static final int PACK_HEADER = 64;
    private static final int PACK_MAX_PARTS = 255;   // (the runtime reader's ceiling, PACK_MAX_PARTS)
    private static final byte[] PACK_MAGIC = "SBPACK01".getBytes(StandardCharsets.US_ASCII);

    /** The game pack in the sent folder: PACK_NONE without game-1.pack; PACK_OK when its header is right and parts 2 to
     *  N are there with their own headers and the same stamp; else PACK_BROKEN (a copy that stopped part way, or parts
     *  from two packs). The format is setup's (android_pack.py). */
    static int packState(File sent) {
        File first = new File(sent, "game-1.pack");
        if (!first.isFile()) {
            return PACK_NONE;
        }
        byte[] head = packHeader(first);
        if (head == null || packField(head, 12) != 1 || packField(head, 16) < 1 || packField(head, 16) > PACK_MAX_PARTS) {
            Log.w(TAG, "the game pack's first part has a wrong header");
            return PACK_BROKEN;
        }
        long count = packField(head, 16);
        for (int k = 2; k <= count; k++) {
            File part = new File(sent, "game-" + k + ".pack");
            byte[] h = part.isFile() ? packHeader(part) : null;
            if (h == null || packField(h, 12) != k || packField(h, 16) != count
                    || !Arrays.equals(Arrays.copyOfRange(h, 40, PACK_HEADER), Arrays.copyOfRange(head, 40, PACK_HEADER))) {
                Log.w(TAG, "the game pack's part " + k + " of " + count + " is missing or from another copy");
                return PACK_BROKEN;
            }
        }
        return packSizesFit(sent, head, (int) count) ? PACK_OK : PACK_BROKEN;
    }

    /** Whether each part is at least as long as its last file ends, from part 1's index (one buffered read, about 1 MB):
     *  a copy cut off inside a part is too short. Also checks that the index lies inside part 1. */
    private static boolean packSizesFit(File sent, byte[] head, int count) {
        ByteBuffer hb = ByteBuffer.wrap(head).order(ByteOrder.LITTLE_ENDIAN);
        long entries = hb.getInt(20) & 0xFFFFFFFFL;
        long indexAt = hb.getLong(24), indexSize = hb.getLong(32);
        File first = new File(sent, "game-1.pack");
        if (indexAt < PACK_HEADER || indexSize < 0 || indexSize > (256L << 20) || indexAt + indexSize > first.length()) {
            Log.w(TAG, "the game pack's index does not fit in its first part");
            return false;
        }
        long[] need = new long[count + 1];
        need[1] = indexAt + indexSize;
        byte[] index = new byte[(int) indexSize];
        try (RandomAccessFile f = new RandomAccessFile(first, "r")) {
            f.seek(indexAt);
            f.readFully(index);
        } catch (IOException e) {
            Log.w(TAG, "the game pack's index could not be read: " + e);
            return false;
        }
        ByteBuffer b = ByteBuffer.wrap(index).order(ByteOrder.LITTLE_ENDIAN);
        for (long i = 0; i < entries; i++) {
            if (b.remaining() < 32) {
                return false;
            }
            int kind = b.get() & 0xFF, part = b.get() & 0xFF, nameLen = b.getShort() & 0xFFFF;
            b.getInt();
            long offset = b.getLong(), size = b.getLong();
            b.getLong();   // (the date)
            if (b.remaining() < nameLen) {
                return false;
            }
            b.position(b.position() + nameLen);
            if (kind == 0 && size > 0) {
                if (part < 1 || part > count || offset < 0 || size < 0) {
                    return false;
                }
                need[part] = Math.max(need[part], offset + size);
            }
        }
        for (int k = 1; k <= count; k++) {
            if (new File(sent, "game-" + k + ".pack").length() < need[k]) {
                Log.w(TAG, "the game pack's part " + k + " is shorter than its files need: the copy stopped part way");
                return false;
            }
        }
        return true;
    }

    /** A pack part's 64-byte header, or null when the file is too short or does not start with the magic. */
    private static byte[] packHeader(File part) {
        byte[] h = new byte[PACK_HEADER];
        try (RandomAccessFile f = new RandomAccessFile(part, "r")) {
            f.readFully(h);
        } catch (IOException e) {
            return null;
        }
        return Arrays.equals(Arrays.copyOf(h, PACK_MAGIC.length), PACK_MAGIC) ? h : null;
    }

    private static long packField(byte[] h, int at) {
        return ByteBuffer.wrap(h).order(ByteOrder.LITTLE_ENDIAN).getInt(at) & 0xFFFFFFFFL;
    }

    private static void takeInSent(File files) throws Exception {
        File sent = sentFolder();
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
        List<File> games = gameFolders(sent);
        File inputs = new File(sent, "inputs");
        int packState = packState(sent);
        boolean pack = packState == PACK_OK;
        // (a broken pack is not left for a game folder: startProblem says the copy isn't complete; none, or more than
        // one folder: it says so too)
        if ((pack || (packState == PACK_NONE && games.size() == 1)) && inputs.isDirectory()) {
            Os.setenv("PS3_VFS_ROOT", pack ? new File(sent, "game-1.pack").getAbsolutePath()
                    : games.get(0).getAbsolutePath(), false);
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

    // ---- What the start needs -----------------------------------------------------------------------------------
    // The first start, and any start the files are not right for (docs/203 s11): the app may read the phone's files
    // (Android's All files access, which the player turns on), the sent folder is there with the module and setup's
    // prepared copies, the module fits this app (its stamp) and the game is in it (the pack, or one game folder). Else NoticeActivity says
    // what to do, in place of the game. A developer's knobs.txt that names the game folder (tools/android/
    // spike_push.sh) leaves only the access and the module's stamp to check.

    /** What keeps the game from starting: a title, a text and the notice's button (NoticeActivity's ACTION_*); null
     *  when nothing does. */
    private String[] startProblem(File files) {
        String name = appName();
        if (!Environment.isExternalStorageManager()) {
            Log.w(TAG, "no all-files access: the notice asks for it");
            return new String[] {
                "Allow access to your files",
                name + " reads the game files you copy to this device. Tap Allow access, turn the switch on, then "
                        + "go back.",
                NoticeActivity.ACTION_ACCESS,
            };
        }
        File sent = sentFolder();
        boolean developer = developerGame();
        if (!developer && !sent.isDirectory()) {
            Log.w(TAG, "no " + sent + ": the notice says to copy it");
            return new String[] {
                "Copy the game files to this device",
                "On your PC, open " + name + " and choose Prepare for Android. Copy the folder it opens, " + SENT
                        + ", to this device's internal storage (not an SD card).",
                NoticeActivity.ACTION_RETRY,
            };
        }
        if (!developer && !new File(files, "des_game.so").isFile()) {
            if (new File(sent, "des_game.so").isFile()) {   // (there, but taking it in failed: takeInSent's log)
                return new String[] {
                    "The game files could not be set up",
                    "Copying the game's code from the " + SENT + " folder into " + name + " failed. Make some room "
                            + "on this device, then try again.",
                    NoticeActivity.ACTION_RETRY,
                };
            }
            return missing("des_game.so");
        }
        String[] module = moduleProblem(files, name);
        if (module != null || developer) {
            return module;
        }
        if (!new File(sent, "inputs/PS3_GAME/USRDIR/EBOOT.elf").isFile()) {
            return missing("inputs folder");
        }
        int pack = packState(sent);
        if (pack == PACK_OK) {
            return null;
        }
        if (pack == PACK_BROKEN) {
            return new String[] {
                "The copy isn't complete",
                "Some of the game files in the " + SENT + " folder on this device are missing or are from another "
                        + "copy. Copy the " + SENT + " folder from your PC again.",
                NoticeActivity.ACTION_RETRY,
            };
        }
        List<File> games = gameFolders(sent);
        if (games.isEmpty()) {
            Log.w(TAG, "no game in " + sent);
            return new String[] {
                "The game is missing",
                "The " + SENT + " folder on this device has no game in it. Copy the " + SENT + " folder from your "
                        + "PC again: Prepare for Android puts the game in it.",
                NoticeActivity.ACTION_RETRY,
            };
        }
        if (games.size() > 1) {
            StringBuilder names = new StringBuilder();
            for (File g : games) {
                names.append(names.length() > 0 ? ", " : "").append(g.equals(sent) ? SENT + " itself" : g.getName());
            }
            Log.w(TAG, "more than one game folder in " + sent + ": " + names);
            return new String[] {
                "More than one game folder",
                "The " + SENT + " folder on this device holds more than one game folder (" + names + "). Keep only "
                        + "the one " + name + " uses on your PC.",
                NoticeActivity.ACTION_RETRY,
            };
        }
        return null;
    }

    private static String[] missing(String what) {
        Log.w(TAG, "the sent folder has no " + what);
        return new String[] {
            "Some game files are missing",
            "The " + SENT + " folder on this device has no " + what + ". Copy the folder from your PC again: a copy "
                    + "that stopped part way leaves files out.",
            NoticeActivity.ACTION_RETRY,
        };
    }

    /** A developer's knobs.txt (tools/android/spike_push.sh) names the game folder itself. */
    private static boolean developerGame() {
        try {
            for (String line : Files.readAllLines(new File(homeFolder(), "knobs.txt").toPath())) {
                if (line.trim().startsWith("PS3_VFS_ROOT=")) {
                    return true;
                }
            }
        } catch (IOException e) {
            // (no knobs.txt, or one that cannot be read: not a developer's game)
        }
        return false;
    }

    /** The app's shown name (PRODUCT_NAME's: build_apk.py). */
    private String appName() {
        return getApplicationInfo().loadLabel(getPackageManager()).toString();
    }

    // ---- The game module's stamp --------------------------------------------------------------------------------
    // The PC builds the game module from the same scripts and sources as this app, and writes their stamp beside it
    // (des_game.stamp; module_stamp.py, docs/203 s10). The APK holds its own (assets/module_stamp). A module from
    // another version would start and then fail in odd ways, so the app runs none whose stamp is missing or differs.
    // No module at all: the usual start (a developer's; startProblem asks the player for one).

    /** Why the module in the app's folder does not fit this app, as startProblem's; null when it fits. */
    private String[] moduleProblem(File files, String name) {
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
        // (The PC's folder always holds a module and an app that fit each other: setup's android step checks.)
        return new String[] {
            "The game files need copying again",
            "The game files on this device were made for another version of " + name + ". On your PC, choose "
                    + "Prepare for Android in " + name + " again, copy the " + SENT + " folder to this device, and "
                    + "install the app from that folder.",
            NoticeActivity.ACTION_RETRY,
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
                File reports = new File(homeFolder(), "reports");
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
}
