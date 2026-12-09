// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// PSXR on Quest and the VIVE XR Elite: a plain activity that loads libpsxr.so and runs
// psxr-vrhost (src/vr/android/android_main.cpp) on a thread of its own. Azahar VR's
// AzaharVrActivity, without Qt and the updater.
package io.github.simplysanatori.psxr;

import android.Manifest;
import android.app.Activity;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.content.res.AssetManager;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.os.Handler;
import android.os.Looper;
import android.os.Process;
import android.provider.Settings;
import android.util.Log;
import android.view.WindowManager;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;

public class PsxrActivity extends Activity {
    private static final String TAG = "PSXR";
    /// am start ... --ez probe true: only open the three cores and log what they are, then quit.
    private static final String EXTRA_PROBE = "probe";
    private static boolean sLibsLoaded = false;

    private Thread mNativeThread;
    private volatile boolean mStarted = false;
    private volatile boolean mDestroyed = false;
    private long mUpdateTime = 0;
    private boolean mAskedForFiles = false;
    private boolean mLeftForFiles = false;
    private final Handler mHandler = new Handler(Looper.getMainLooper());
    private final Runnable mPoll = new Runnable() {
        @Override
        public void run() {
            if (!mAskedForFiles || mDestroyed) {
                return;
            }
            if (Environment.isExternalStorageManager()) {
                mAskedForFiles = false;
                startNative();
                return;
            }
            mHandler.postDelayed(this, 500);
        }
    };

    private static native int nativeRun(Activity activity, String nativeLibDir, String filesDir,
                                        String dataDir, boolean probeOnly);
    private static native void nativeResumed();

    private static volatile boolean sInFront = false;

    // The native side asks before it starts the host again after a session stop.
    static boolean isInFront() {
        return sInFront;
    }

    private static synchronized void loadNativeLibraries() {
        if (sLibsLoaded) {
            return;
        }
        for (String lib : new String[] {"openxr_loader", "psxr"}) {
            System.loadLibrary(lib);
            Log.i(TAG, "Loaded lib" + lib + ".so");
        }
        sLibsLoaded = true;
    }

    // The assets as files (the shader set): kept from the last start unless the app was updated.
    private void extractAssets(String dir, File dst) {
        AssetManager am = getAssets();
        String[] names;
        try {
            names = am.list(dir);
        } catch (IOException e) {
            return;
        }
        if (names == null || names.length == 0) { // a file
            if (dst.exists() && dst.length() > 0 && dst.lastModified() >= mUpdateTime) {
                return;
            }
            File parent = dst.getParentFile();
            if (parent != null) {
                parent.mkdirs();
            }
            try (InputStream in = am.open(dir); FileOutputStream out = new FileOutputStream(dst)) {
                byte[] buf = new byte[65536];
                int n;
                while ((n = in.read(buf)) > 0) {
                    out.write(buf, 0, n);
                }
            } catch (IOException e) {
                Log.w(TAG, "Asset " + dir + ": " + e.getMessage());
            }
            return;
        }
        for (String name : names) {
            extractAssets(dir.isEmpty() ? name : dir + "/" + name, new File(dst, name));
        }
    }

    private boolean probeOnly() {
        Intent i = getIntent();
        return i != null && i.getBooleanExtra(EXTRA_PROBE, false);
    }

    // HTC's settings have no All Files Access page (and a 2D page over VR has no controls there).
    private static boolean isMeta() {
        String m = Build.MANUFACTURER == null ? "" : Build.MANUFACTURER.toLowerCase();
        return m.contains("oculus") || m.contains("meta");
    }

    private boolean hasFileAccess() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            return Environment.isExternalStorageManager();
        }
        return checkSelfPermission(Manifest.permission.WRITE_EXTERNAL_STORAGE)
                == PackageManager.PERMISSION_GRANTED;
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        try {
            mUpdateTime = getPackageManager().getPackageInfo(getPackageName(), 0).lastUpdateTime;
        } catch (PackageManager.NameNotFoundException e) {
            Log.w(TAG, "No package info: " + e.getMessage());
        }
        // /sdcard/PSXR wants All Files Access: asked once, on Meta's headsets only.
        if (!probeOnly() && isMeta() && Build.VERSION.SDK_INT >= Build.VERSION_CODES.R
                && !Environment.isExternalStorageManager()) {
            try {
                startActivity(new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
                        Uri.parse("package:" + getPackageName())));
                mAskedForFiles = true;
                mHandler.postDelayed(mPoll, 500);
                return;
            } catch (Exception e) {
                Log.w(TAG, "No All Files Access page: " + e.getMessage());
            }
        }
        startNative();
    }

    @Override
    protected void onPause() {
        sInFront = false;
        super.onPause();
        mLeftForFiles = mAskedForFiles;
    }

    @Override
    protected void onResume() {
        super.onResume();
        sInFront = true;
        if (sLibsLoaded) {
            nativeResumed();
        }
        if (mAskedForFiles && (mLeftForFiles || Environment.isExternalStorageManager())) {
            mAskedForFiles = false;
            startNative();
        }
    }

    private void startNative() {
        if (mStarted) {
            return;
        }
        final File filesDir = getFilesDir();
        extractAssets("shaders", new File(filesDir, "shaders"));
        extractAssets("system", new File(filesDir, "system")); // the cores' packs

        // /sdcard/PSXR (roms, bios, saves); without the access, the app's own external folder.
        File data = new File(Environment.getExternalStorageDirectory(), "PSXR");
        if (!hasFileAccess() || (!data.exists() && !data.mkdirs())) {
            File appExt = getExternalFilesDir(null);
            data = appExt != null ? appExt : filesDir;
            Log.w(TAG, "No /sdcard/PSXR: using " + data.getAbsolutePath());
        }
        loadNativeLibraries();

        final String libDir = getApplicationInfo().nativeLibraryDir;
        final String filesPath = filesDir.getAbsolutePath();
        final String dataPath = data.getAbsolutePath();
        final boolean probe = probeOnly();
        mStarted = true;
        mNativeThread = new Thread(null, () -> {
            int rc = -1;
            try {
                rc = nativeRun(PsxrActivity.this, libDir, filesPath, dataPath, probe);
            } catch (Throwable t) {
                Log.e(TAG, "Uncaught exception in the native thread", t);
            }
            Log.i(TAG, "native thread exited: " + rc);
            runOnUiThread(() -> {
                if (!isFinishing()) {
                    finish();
                }
            });
        }, "PsxrMain", 16L * 1024 * 1024);
        mNativeThread.start();
    }

    @Override
    protected void onDestroy() {
        super.onDestroy();
        mDestroyed = true;
        mHandler.removeCallbacksAndMessages(null);
        // The host cannot start twice in a process: the next start gets a fresh one.
        Process.killProcess(Process.myPid());
    }
}
