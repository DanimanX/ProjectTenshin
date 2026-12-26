package org.danimanx.projecttenshin;

import android.content.ContentResolver;
import android.net.Uri;
import android.os.ParcelFileDescriptor;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.channels.FileChannel;
import java.nio.charset.StandardCharsets;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashSet;
import java.util.List;
import java.util.Locale;
import java.util.Set;

/**
 * Native on-the-fly Xbox XISO / Redump XDVDFS extractor over Android SAF FileChannel.
 * Streams files directly out of a user-selected .iso URI without copying the 4.5 GB ISO first.
 */
final class XisoExtractor {
    private static final long SECTOR_SIZE = 2048L;
    private static final long HEADER_SECTOR = 32L;
    private static final byte[] MAGIC = "MICROSOFT*XBOX*MEDIA".getBytes(StandardCharsets.US_ASCII);
    private static final int ATTR_DIRECTORY = 0x10;
    private static final long[] CANDIDATE_OFFSETS = new long[] {
        0x00000000L, // Raw / trimmed XISO
        0x18300000L, // Full Redump / retail Original Xbox DVD (387 MiB video partition)
        0x0FD90000L, // XGD2 fallback
        0x02080000L, // XGD3 fallback
    };

    interface ProgressListener {
        void onProgress(int filesDone, int filesTotal, long bytesDone, long bytesTotal, String currentFile);
    }

    private static final class Entry {
        final String relPath;
        final long offset;
        final long size;
        final boolean isDir;

        Entry(String relPath, long offset, long size, boolean isDir) {
            this.relPath = relPath;
            this.offset = offset;
            this.size = size;
            this.isDir = isDir;
        }
    }

    private static void readFully(FileChannel ch, long pos, byte[] dst, int len) throws IOException {
        ByteBuffer bb = ByteBuffer.wrap(dst, 0, len);
        long cur = pos;
        while (bb.hasRemaining()) {
            int n = ch.read(bb, cur);
            if (n < 0) throw new IOException("Unexpected EOF at offset " + cur);
            cur += n;
        }
    }

    private static boolean isSafeName(String name) {
        if (name == null || name.isEmpty() || name.equals(".") || name.equals("..")) return false;
        for (int i = 0; i < name.length(); i++) {
            char c = name.charAt(i);
            if (c < 0x20 || c == '/' || c == '\\' || c == ':' || c == '*'
                || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') {
                return false;
            }
        }
        return true;
    }

    private static long[] findPartition(FileChannel ch, long isoSize) throws IOException {
        byte[] header = new byte[(int) SECTOR_SIZE];
        for (long base : CANDIDATE_OFFSETS) {
            long hdrOff = base + HEADER_SECTOR * SECTOR_SIZE;
            if (hdrOff + SECTOR_SIZE > isoSize) continue;
            readFully(ch, hdrOff, header, header.length);
            boolean headOk = true;
            for (int i = 0; i < MAGIC.length; i++) {
                if (header[i] != MAGIC[i] || header[0x7EC + i] != MAGIC[i]) {
                    headOk = false;
                    break;
                }
            }
            if (headOk) {
                ByteBuffer bb = ByteBuffer.wrap(header).order(ByteOrder.LITTLE_ENDIAN);
                long rootSector = bb.getInt(20) & 0xFFFFFFFFL;
                long rootSize = bb.getInt(24) & 0xFFFFFFFFL;
                return new long[] { base, rootSector, rootSize };
            }
        }
        return null;
    }

    private static void walkDir(FileChannel ch, long isoSize, long partOff,
                                long dirSector, long dirSize, String prefix,
                                int depth, List<Entry> out) throws IOException {
        if (depth > 32) throw new IOException("XISO directory nesting exceeds limit");
        if (dirSize == 0L) return;
        if (dirSize > 16L * 1024L * 1024L) throw new IOException("XISO directory table exceeds 16 MiB");
        long tableOff = partOff + dirSector * SECTOR_SIZE;
        if (tableOff + dirSize > isoSize) throw new IOException("XISO directory table out of bounds");

        byte[] table = new byte[(int) dirSize];
        readFully(ch, tableOff, table, table.length);
        ByteBuffer bb = ByteBuffer.wrap(table).order(ByteOrder.LITTLE_ENDIAN);

        ArrayDeque<Integer> stack = new ArrayDeque<>();
        Set<Integer> visited = new HashSet<>();
        stack.push(0);

        while (!stack.isEmpty()) {
            int off = stack.pop();
            if (off < 0 || off == 0xFFFF * 4 || off + 14 > table.length) continue;
            if (!visited.add(off)) continue;

            int left = bb.getShort(off) & 0xFFFF;
            int right = bb.getShort(off + 2) & 0xFFFF;
            long sector = bb.getInt(off + 4) & 0xFFFFFFFFL;
            long size = bb.getInt(off + 8) & 0xFFFFFFFFL;
            int attr = table[off + 12] & 0xFF;
            int nameLen = table[off + 13] & 0xFF;

            if (left != 0 && left != 0xFFFF) stack.push(left * 4);
            if (right != 0 && right != 0xFFFF) stack.push(right * 4);

            if (nameLen == 0 || off + 14 + nameLen > table.length) continue;
            String name = new String(table, off + 14, nameLen, StandardCharsets.US_ASCII);
            if (!isSafeName(name)) throw new IOException("Unsafe path component in XISO: " + name);

            String rel = prefix.isEmpty() ? name : (prefix + "/" + name);
            if ((attr & ATTR_DIRECTORY) != 0) {
                out.add(new Entry(rel, 0L, 0L, true));
                walkDir(ch, isoSize, partOff, sector, size, rel, depth + 1, out);
            } else {
                long foff = partOff + sector * SECTOR_SIZE;
                if (size > 0L && foff + size > isoSize) {
                    throw new IOException("File extends past end of XISO: " + rel);
                }
                out.add(new Entry(rel, foff, size, false));
            }
        }
    }

    /**
     * Extracts all files from an Xbox XISO / Redump ISO URI into destDir.
     * Returns the absolute path to default.xbe if found, or empty string otherwise.
     */
    static String extractFromUri(ContentResolver cr, Uri isoUri, File destDir,
                                 ProgressListener listener) throws IOException {
        try (ParcelFileDescriptor pfd = cr.openFileDescriptor(isoUri, "r")) {
            if (pfd == null) throw new IOException("Cannot open selected ISO file");
            try (FileInputStream fis = new FileInputStream(pfd.getFileDescriptor());
                 FileChannel ch = fis.getChannel()) {
                long isoSize = ch.size();
                long[] part = findPartition(ch, isoSize);
                if (part == null) {
                    throw new IOException(
                        "Not a valid Xbox XISO / Redump ISO (MICROSOFT*XBOX*MEDIA header not found)");
                }
                List<Entry> entries = new ArrayList<>();
                walkDir(ch, isoSize, part[0], part[1], part[2], "", 0, entries);

                int totalFiles = 0;
                long totalBytes = 0L;
                for (Entry e : entries) {
                    if (!e.isDir) {
                        totalFiles++;
                        totalBytes += e.size;
                    }
                }
                if (totalFiles == 0) throw new IOException("XISO contains no files");
                if (!destDir.exists() && !destDir.mkdirs()) {
                    throw new IOException("Cannot create destination directory");
                }

                byte[] buf = new byte[512 * 1024];
                int filesDone = 0;
                long bytesDone = 0L;
                String xbePath = "";

                for (Entry e : entries) {
                    File outFile = new File(destDir, e.relPath);
                    if (e.isDir) {
                        if (!outFile.exists()) outFile.mkdirs();
                        continue;
                    }
                    File parent = outFile.getParentFile();
                    if (parent != null && !parent.exists()) parent.mkdirs();

                    try (FileOutputStream fos = new FileOutputStream(outFile)) {
                        long remaining = e.size;
                        long pos = e.offset;
                        long lastUi = 0L;
                        while (remaining > 0L) {
                            int chunk = (int) Math.min(remaining, buf.length);
                            readFully(ch, pos, buf, chunk);
                            fos.write(buf, 0, chunk);
                            pos += chunk;
                            remaining -= chunk;
                            bytesDone += chunk;
                            long now = System.currentTimeMillis();
                            if (listener != null && now - lastUi >= 120L) {
                                lastUi = now;
                                listener.onProgress(filesDone, totalFiles, bytesDone, totalBytes, e.relPath);
                            }
                        }
                    }
                    filesDone++;
                    String lo = e.relPath.toLowerCase(Locale.US);
                    if ((lo.equals("default.xbe") || lo.endsWith("/default.xbe")) && xbePath.isEmpty()) {
                        xbePath = outFile.getAbsolutePath();
                    }
                    if (listener != null) {
                        listener.onProgress(filesDone, totalFiles, bytesDone, totalBytes, e.relPath);
                    }
                }
                return xbePath;
            }
        }
    }
}
