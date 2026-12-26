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
import org.libsdl.app.SDLActivity;

public class ProjectTenshinActivity extends SDLActivity {
    private static final int REQ_PICK_DISC_TREE = 5001;

    private volatile CountDownLatch discLatch;
    private volatile String discResult = "";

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

    // Called via JNI from C++ SDLThread to import the user's extracted DOA3 disc folder
    // (containing default.xbe and game data) into the app's private external disc/ directory.
    public String pickAndCopyDiscFolder() {
        discResult = "";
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
        return discResult != null ? discResult : "";
    }

    private void showDiscPrompt(String title, String message) {
        new AlertDialog.Builder(this)
            .setTitle(title)
            .setMessage(message)
            .setCancelable(false)
            .setPositiveButton("Choose Folder", (d, w) -> launchFolderPicker())
            .setNegativeButton("Cancel", (d, w) -> finishDiscPick(""))
            .show();
    }

    private void launchFolderPicker() {
        try {
            Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE);
            intent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
            startActivityForResult(intent, REQ_PICK_DISC_TREE);
        } catch (Exception e) {
            showDiscPrompt("Folder Picker Unavailable",
                "Could not open Android folder picker: " + e.getMessage()
                + "\n\nCopy your extracted DOA3 disc into:\n" + getDiscDir().getAbsolutePath());
        }
    }

    private void finishDiscPick(String path) {
        discResult = path != null ? path : "";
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
        if (requestCode == REQ_PICK_DISC_TREE) {
            if (resultCode != RESULT_OK || data == null || data.getData() == null) {
                finishDiscPick("");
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

    private static boolean hasDoa3Entry(List<DocItem> items) {
        for (DocItem it : items) {
            String lo = it.relPath.toLowerCase(Locale.US);
            if (lo.equals("default.xbe") || lo.endsWith("/default.xbe") || lo.endsWith(".iso")) {
                return true;
            }
        }
        return false;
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
                if (!hasDoa3Entry(files)) {
                    runOnUiThread(() -> {
                        progressDlg.dismiss();
                        showDiscPrompt("DOA3 Disc Not Found",
                            "No default.xbe or .iso file was found in the selected folder.\n\n"
                            + "Please select your extracted Dead or Alive 3 disc folder.");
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
                    finishDiscPick(finalPath);
                });
            } catch (Exception e) {
                final String err = e.getMessage() != null ? e.getMessage() : e.toString();
                runOnUiThread(() -> {
                    progressDlg.dismiss();
                    showDiscPrompt("Copy Failed",
                        "Failed to copy DOA3 disc files: " + err + "\n\nCheck free storage and try again.");
                });
            }
        }, "ProjectTenshinDiscCopy").start();
    }
}
