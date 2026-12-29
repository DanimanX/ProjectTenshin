package org.danimanx.projecttenshin;

import android.app.AlertDialog;
import android.content.ContentResolver;
import android.content.Intent;
import android.database.Cursor;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.provider.DocumentsContract;
import android.view.View;
import android.view.WindowManager;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.TextView;
import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.atomic.AtomicInteger;
import org.libsdl.app.SDLActivity;

public class ProjectTenshinActivity extends SDLActivity {
    private static final int REQ_PICK_DISC_TREE = 5001;
    private static final int REQ_PICK_ISO_FILE = 5002;

    // Async SAF picker states polled from C++ without blocking SDLThread
    private static final int PICK_IDLE = 0;
    private static final int PICK_BUSY = 1;
    private static final int PICK_DONE = 2;
    private static final int PICK_CANCELLED = 3;

    private final AtomicInteger pickState = new AtomicInteger(PICK_IDLE);
    private volatile CountDownLatch discLatch;
    private volatile String discResult = "";
    private volatile String discMessage = "";

    private static class DocItem {
        final String relPath;
        final Uri uri;
        final long size;
        DocItem(String relPath, Uri uri, long size) {
            this.relPath = relPath;
            this.uri = uri;
            this.size = size;
        }
    }

    @Override
    protected String[] getLibraries() {
        return new String[] {
            "SDL3",
            "main"
        };
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
            WindowManager.LayoutParams lp = getWindow().getAttributes();
            lp.layoutInDisplayCutoutMode =
                WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
            getWindow().setAttributes(lp);
        }
        applyImmersiveMode();
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus) {
            applyImmersiveMode();
        }
    }

    @SuppressWarnings("deprecation")
    private void applyImmersiveMode() {
        View decor = getWindow().getDecorView();
        decor.setSystemUiVisibility(
            View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
            | View.SYSTEM_UI_FLAG_LAYOUT_STABLE
            | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
            | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
            | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
            | View.SYSTEM_UI_FLAG_FULLSCREEN
        );
    }

    // Non-blocking SAF folder picker for use while the SDL3 window/renderer is active.
    // SDLThread MUST NOT block during startActivityForResult so Android onPause/onResume
    // and EGL surface teardown/recreation run cleanly without causing a black screen.
    public void startPickDiscFolder() {
        if (!pickState.compareAndSet(PICK_IDLE, PICK_BUSY)) {
            return;
        }
        discResult = "";
        discMessage = "Selecting DOA3 disc folder...";
        discLatch = null;
        runOnUiThread(() -> showDiscPrompt(
            "Dead or Alive 3 Disc Folder",
            "ProjectTenshin does not include game files.\n\n"
            + "Select the extracted Dead or Alive 3 Xbox disc folder (containing default.xbe "
            + "and .afs files) to import it into ProjectTenshin's private storage."
        ));
    }

    public int getPickDiscState() {
        return pickState.get();
    }

    public String consumePickDiscResult() {
        String res = discResult != null ? discResult : "";
        pickState.set(PICK_IDLE);
        return res;
    }

    public String getPickDiscMessage() {
        return discMessage != null ? discMessage : "";
    }

    // Blocking variant used ONLY before SDL_CreateWindow in local BYOD AOT builds.
    public String pickAndCopyDiscFolder() {
        discResult = "";
        discMessage = "";
        pickState.set(PICK_BUSY);
        discLatch = new CountDownLatch(1);
        runOnUiThread(() -> showDiscPrompt(
            "Dead or Alive 3 Disc Folder",
            "ProjectTenshin does not include game files.\n\n"
            + "Select the extracted Dead or Alive 3 Xbox disc folder (containing default.xbe) "
            + "to copy it into ProjectTenshin's private storage."
        ));
        try {
            discLatch.await();
        } catch (InterruptedException ignored) {
            Thread.currentThread().interrupt();
        }
        pickState.set(PICK_IDLE);
        return discResult != null ? discResult : "";
    }

    // Blocking alert shown before Vulkan startup if the imported default.xbe
    // does not match the DOA3 region compiled into this AOT APK (e.g. Japan 3.1
    // disc imported into a USA 3.0 APK). Lets the user replace the disc or exit.
    public String showDiscMismatchAndRepick(final String title, final String message) {
        discResult = "";
        discMessage = "";
        pickState.set(PICK_BUSY);
        discLatch = new CountDownLatch(1);
        runOnUiThread(() -> new AlertDialog.Builder(this)
            .setTitle(title != null && !title.isEmpty() ? title : "Incompatible DOA3 Disc Region")
            .setMessage(message != null ? message : "The imported Dead or Alive 3 disc does not match this build.")
            .setCancelable(false)
            .setPositiveButton("Choose Matching ISO", (d, w) -> {
                clearDiscDir(getDiscDir());
                launchIsoPicker();
            })
            .setNeutralButton("Choose Folder", (d, w) -> {
                clearDiscDir(getDiscDir());
                launchFolderPicker();
            })
            .setNegativeButton("Exit", (d, w) -> {
                finishDiscPick("", "Incompatible disc region.", false);
                finish();
            })
            .show());
        try {
            discLatch.await();
        } catch (InterruptedException ignored) {
            Thread.currentThread().interrupt();
        }
        pickState.set(PICK_IDLE);
        return discResult != null ? discResult : "";
    }

    private static void clearDiscDir(File dir) {
        if (dir == null || !dir.isDirectory()) return;
        File[] children = dir.listFiles();
        if (children == null) return;
        for (File child : children) {
            if (child.isDirectory()) {
                clearDiscDir(child);
            }
            //noinspection ResultOfMethodCallIgnored
            child.delete();
        }
    }

    private void showDiscPrompt(String title, String message) {
        new AlertDialog.Builder(this)
            .setTitle(title)
            .setMessage(message)
            .setCancelable(false)
            .setPositiveButton("Choose ISO File", (d, w) -> launchIsoPicker())
            .setNeutralButton("Choose Folder", (d, w) -> launchFolderPicker())
            .setNegativeButton("Cancel", (d, w) -> finishDiscPick("", "Import cancelled.", false))
            .show();
    }

    private void launchIsoPicker() {
        try {
            Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
            intent.addCategory(Intent.CATEGORY_OPENABLE);
            intent.setType("*/*");
            intent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
            startActivityForResult(intent, REQ_PICK_ISO_FILE);
        } catch (Exception e) {
            finishDiscPick("", "ISO picker unavailable: " + e.getMessage(), false);
        }
    }

    private void launchFolderPicker() {
        try {
            Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE);
            intent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
            startActivityForResult(intent, REQ_PICK_DISC_TREE);
        } catch (Exception e) {
            finishDiscPick("", "Folder picker unavailable: " + e.getMessage(), false);
        }
    }

    private void finishDiscPick(String path, String message, boolean success) {
        discResult = path != null ? path : "";
        discMessage = message != null ? message : "";
        pickState.set(success ? PICK_DONE : PICK_CANCELLED);
        CountDownLatch latch = discLatch;
        if (latch != null) latch.countDown();
    }

    private File getDiscDir() {
        File base = getExternalFilesDir(null);
        if (base == null) base = getFilesDir();
        File discDir = new File(base, "disc");
        if (!discDir.exists()) discDir.mkdirs();
        return discDir;
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        if (requestCode == REQ_PICK_ISO_FILE) {
            if (resultCode != RESULT_OK || data == null || data.getData() == null) {
                finishDiscPick("", "No ISO selected.", false);
                return;
            }
            extractIsoFromUri(data.getData());
            return;
        }
        if (requestCode == REQ_PICK_DISC_TREE) {
            if (resultCode != RESULT_OK || data == null || data.getData() == null) {
                finishDiscPick("", "No folder selected.", false);
                return;
            }
            Uri treeUri = data.getData();
            try {
                getContentResolver().takePersistableUriPermission(
                    treeUri, Intent.FLAG_GRANT_READ_URI_PERMISSION);
            } catch (Exception ignored) {
            }
            copyDiscFromTree(treeUri);
            return;
        }
        super.onActivityResult(requestCode, resultCode, data);
    }

    private void collectTreeFiles(Uri treeUri, String parentDocId, String relPrefix,
                                  int depth, List<DocItem> out) {
        if (depth > 4) return;
        ContentResolver cr = getContentResolver();
        Uri childrenUri = DocumentsContract.buildChildDocumentsUriUsingTree(treeUri, parentDocId);
        String[] proj = new String[] {
            DocumentsContract.Document.COLUMN_DOCUMENT_ID,
            DocumentsContract.Document.COLUMN_DISPLAY_NAME,
            DocumentsContract.Document.COLUMN_MIME_TYPE,
            DocumentsContract.Document.COLUMN_SIZE
        };
        try (Cursor c = cr.query(childrenUri, proj, null, null, null)) {
            if (c == null) return;
            while (c.moveToNext()) {
                String docId = c.getString(0);
                String name = c.getString(1);
                String mime = c.getString(2);
                long size = c.isNull(3) ? 0L : c.getLong(3);
                if (name == null || name.isEmpty()) continue;
                String rel = relPrefix.isEmpty() ? name : (relPrefix + "/" + name);
                if (DocumentsContract.Document.MIME_TYPE_DIR.equals(mime)) {
                    collectTreeFiles(treeUri, docId, rel, depth + 1, out);
                } else {
                    Uri docUri = DocumentsContract.buildDocumentUriUsingTree(treeUri, docId);
                    out.add(new DocItem(rel, docUri, Math.max(0L, size)));
                }
            }
        } catch (Exception ignored) {
        }
    }

    private static boolean hasDefaultXbe(List<DocItem> items) {
        for (DocItem it : items) {
            String lo = it.relPath.toLowerCase(Locale.US);
            if (lo.equals("default.xbe") || lo.endsWith("/default.xbe")) {
                return true;
            }
        }
        return false;
    }

    private static DocItem findIsoItem(List<DocItem> items) {
        for (DocItem it : items) {
            if (it.relPath.toLowerCase(Locale.US).endsWith(".iso")) {
                return it;
            }
        }
        return null;
    }

    private void extractIsoFromUri(Uri isoUri) {
        final int pad = (int) (20 * getResources().getDisplayMetrics().density);
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(pad, pad, pad, pad);

        final TextView statusText = new TextView(this);
        statusText.setText("Reading Xbox XISO header...");
        box.addView(statusText);

        final ProgressBar bar = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        bar.setIndeterminate(true);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        lp.topMargin = pad / 2;
        box.addView(bar, lp);

        final AlertDialog progressDlg = new AlertDialog.Builder(this)
            .setTitle("Extracting Dead or Alive 3 ISO")
            .setView(box)
            .setCancelable(false)
            .create();
        progressDlg.show();

        new Thread(() -> {
            try {
                File discDir = getDiscDir();
                runOnUiThread(() -> {
                    bar.setIndeterminate(false);
                    bar.setMax(1000);
                    bar.setProgress(0);
                });
                String xbePath = XisoExtractor.extractFromUri(
                    getContentResolver(), isoUri, discDir,
                    (done, total, bytesDone, bytesTotal, currentFile) -> {
                        final int pct = bytesTotal > 0L
                            ? (int) Math.min(1000L, (bytesDone * 1000L) / bytesTotal)
                            : (total > 0 ? (done * 1000) / total : 0);
                        final long curMB = bytesDone / (1024L * 1024L);
                        final long totMB = Math.max(1L, bytesTotal / (1024L * 1024L));
                        runOnUiThread(() -> {
                            bar.setProgress(pct);
                            statusText.setText(String.format(Locale.US,
                                "Extracting (%d/%d): %s\n%d MB / %d MB",
                                done, total, currentFile, curMB, totMB));
                        });
                    });
                final String finalPath = xbePath;
                runOnUiThread(() -> {
                    progressDlg.dismiss();
                    applyImmersiveMode();
                    if (finalPath.isEmpty()) {
                        finishDiscPick("", "ISO extracted, but default.xbe was not found.", false);
                    } else {
                        finishDiscPick(finalPath, "Extracted ISO: " + finalPath, true);
                    }
                });
            } catch (Exception e) {
                final String err = e.getMessage() != null ? e.getMessage() : e.toString();
                runOnUiThread(() -> {
                    progressDlg.dismiss();
                    applyImmersiveMode();
                    finishDiscPick("", "ISO extraction failed: " + err, false);
                });
            }
        }, "ProjectTenshinIsoExtract").start();
    }

    private void copyDiscFromTree(Uri treeUri) {
        final int pad = (int) (20 * getResources().getDisplayMetrics().density);
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(pad, pad, pad, pad);

        final TextView statusText = new TextView(this);
        statusText.setText("Scanning selected DOA3 folder...");
        box.addView(statusText);

        final ProgressBar bar = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        bar.setIndeterminate(true);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        lp.topMargin = pad / 2;
        box.addView(bar, lp);

        final AlertDialog progressDlg = new AlertDialog.Builder(this)
            .setTitle("Importing Dead or Alive 3 Disc")
            .setView(box)
            .setCancelable(false)
            .create();
        progressDlg.show();

        new Thread(() -> {
            try {
                String rootDocId = DocumentsContract.getTreeDocumentId(treeUri);
                List<DocItem> files = new ArrayList<>();
                collectTreeFiles(treeUri, rootDocId, "", 0, files);

                if (!hasDefaultXbe(files)) {
                    final DocItem isoItem = findIsoItem(files);
                    if (isoItem != null) {
                        runOnUiThread(() -> {
                            progressDlg.dismiss();
                            extractIsoFromUri(isoItem.uri);
                        });
                        return;
                    }
                    runOnUiThread(() -> {
                        progressDlg.dismiss();
                        applyImmersiveMode();
                        String msg = "No default.xbe or .iso found in the selected folder.";
                        new AlertDialog.Builder(ProjectTenshinActivity.this)
                            .setTitle("DOA3 Disc Not Found")
                            .setMessage("No default.xbe or Xbox .iso file was found in the selected folder.\n\n"
                                + "Select either your Dead or Alive 3 .iso image or extracted disc folder.")
                            .setPositiveButton("OK", (d, w) -> finishDiscPick("", msg, false))
                            .setCancelable(false)
                            .show();
                    });
                    return;
                }

                long totalBytes = 0;
                for (DocItem it : files) totalBytes += it.size;
                final long totalMB = Math.max(1L, totalBytes / (1024L * 1024L));
                final int totalCount = files.size();
                File discDir = getDiscDir();

                runOnUiThread(() -> {
                    bar.setIndeterminate(false);
                    bar.setMax(1000);
                    bar.setProgress(0);
                });

                byte[] buf = new byte[256 * 1024];
                long copiedBytes = 0;
                String xbePath = "";
                ContentResolver cr = getContentResolver();

                for (int i = 0; i < totalCount; i++) {
                    DocItem it = files.get(i);
                    final int idx = i + 1;
                    final String fname = it.relPath;
                    File outFile = new File(discDir, it.relPath);
                    File parent = outFile.getParentFile();
                    if (parent != null && !parent.exists()) parent.mkdirs();

                    try (InputStream in = cr.openInputStream(it.uri);
                         FileOutputStream out = new FileOutputStream(outFile)) {
                        if (in == null) throw new Exception("Cannot open " + it.relPath);
                        int n;
                        long lastUi = 0;
                        while ((n = in.read(buf)) > 0) {
                            out.write(buf, 0, n);
                            copiedBytes += n;
                            long now = System.currentTimeMillis();
                            if (now - lastUi >= 120) {
                                lastUi = now;
                                final long curMB = copiedBytes / (1024L * 1024L);
                                final int pct = totalBytes > 0
                                    ? (int) Math.min(1000L, (copiedBytes * 1000L) / totalBytes)
                                    : (idx * 1000) / totalCount;
                                runOnUiThread(() -> {
                                    bar.setProgress(pct);
                                    statusText.setText(String.format(Locale.US,
                                        "Copying (%d/%d): %s\n%d MB / %d MB",
                                        idx, totalCount, fname, curMB, totalMB));
                                });
                            }
                        }
                    }
                    String lo = it.relPath.toLowerCase(Locale.US);
                    if ((lo.equals("default.xbe") || lo.endsWith("/default.xbe")) && xbePath.isEmpty()) {
                        xbePath = outFile.getAbsolutePath();
                    }
                }

                final String finalPath = xbePath;
                runOnUiThread(() -> {
                    progressDlg.dismiss();
                    applyImmersiveMode();
                    finishDiscPick(finalPath, "Imported: " + finalPath, !finalPath.isEmpty());
                });
            } catch (Exception e) {
                final String err = e.getMessage() != null ? e.getMessage() : e.toString();
                runOnUiThread(() -> {
                    progressDlg.dismiss();
                    applyImmersiveMode();
                    finishDiscPick("", "Copy failed: " + err, false);
                });
            }
        }, "ProjectTenshinDiscCopy").start();
    }
}
