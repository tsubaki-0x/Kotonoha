package org.kotonoha.android;

import android.Manifest;
import android.content.ContentResolver;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.UriPermission;
import android.content.pm.PackageManager;
import android.database.Cursor;
import android.net.Uri;
import android.os.Build;
import android.os.Environment;
import android.provider.DocumentsContract;
import android.provider.DocumentsContract.Document;
import androidx.core.content.FileProvider;

import java.io.IOException;
import java.io.File;
import java.io.InputStream;
import java.nio.file.Files;
import java.util.HashMap;
import java.util.Map;

/** A persisted, read-only SAF tree. Directory listings never open file data. */
public final class DocumentTree {
    private final ContentResolver resolver;
    private final SharedPreferences selection;
    private final Context context;
    private final File localRoot;
    private static final int READ = Intent.FLAG_GRANT_READ_URI_PERMISSION;

    public DocumentTree(Context context) {
        this(context, null);
    }

    public DocumentTree(Context context, File localRoot) {
        this.context = context;
        this.localRoot = localRoot;
        resolver = context.getContentResolver();
        selection = context.getSharedPreferences("document-tree", Context.MODE_PRIVATE);
    }

    public static Intent picker() {
        return new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE).addFlags(READ
                | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION
                | Intent.FLAG_GRANT_PREFIX_URI_PERMISSION);
    }

    public Uri selected() {
        String uri = selection.getString("root", null);
        return uri == null ? null : Uri.parse(uri);
    }

    public static boolean hasExternalStorageAccess(Context context) {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            return Environment.isExternalStorageManager();
        }
        if (context == null) return false;
        boolean readGranted = context.checkSelfPermission(
                Manifest.permission.READ_EXTERNAL_STORAGE)
                == PackageManager.PERMISSION_GRANTED;
        boolean writeGranted = context.checkSelfPermission(
                Manifest.permission.WRITE_EXTERNAL_STORAGE)
                == PackageManager.PERMISSION_GRANTED;
        if (!readGranted || !writeGranted) return false;
        if (Build.VERSION.SDK_INT == Build.VERSION_CODES.Q) {
            return Environment.isExternalStorageLegacy();
        }
        return true;
    }

    public boolean canRead(Uri uri) {
        if (isLocalTree(uri)) return hasExternalStorageAccess(context)
                && localRoot.isDirectory();
        for (UriPermission grant : resolver.getPersistedUriPermissions()) {
            if (grant.isReadPermission() && grant.getUri().equals(uri)) return true;
        }
        return false;
    }

    public Uri activeTree() {
        Uri explicit = selected();
        if (explicit != null) return explicit;
        if (localRoot != null && hasExternalStorageAccess(context)) {
            return Uri.fromFile(localRoot);
        }
        return null;
    }

    private boolean isLocalTree(Uri uri) {
        return localRoot != null && Uri.fromFile(localRoot).equals(uri);
    }

    private String localAuthority() {
        return context.getPackageName() + ".schooldays.downloads";
    }

    private Map<String, Entry> localChildren(Uri parent) throws IOException {
        File directory = localRoot;
        if (parent != null) {
            if (!localAuthority().equals(parent.getAuthority())) throw new IOException();
            java.util.List<String> segments = parent.getPathSegments();
            if (segments.isEmpty() || !"schooldays".equals(segments.get(0))) throw new IOException();
            for (int i = 1; i < segments.size(); ++i) {
                directory = new File(directory, segments.get(i));
            }
        }
        if (!directory.getCanonicalFile().toPath().startsWith(localRoot.getCanonicalFile().toPath()))
            throw new IOException();
        File[] children = directory.listFiles();
        if (children == null) throw new IOException();
        Map<String, Entry> entries = new HashMap<>();
        for (File child : children) {
            if (Thread.currentThread().isInterrupted()) throw new IOException();
            if (Files.isSymbolicLink(child.toPath())) continue;
            if (!child.getCanonicalFile().toPath().startsWith(localRoot.getCanonicalFile().toPath()))
                continue;
            if (!child.isFile() && !child.isDirectory()) continue;
            Uri uri = FileProvider.getUriForFile(context, localAuthority(), child);
            entries.put(child.getName(), new Entry(uri, child.isDirectory(),
                    child.isDirectory() ? -1 : child.length()));
        }
        return entries;
    }

    public void remember(Intent result) throws IOException {
        Uri uri = result.getData();
        if (uri == null || !DocumentsContract.isTreeUri(uri)
                || (result.getFlags() & READ) == 0) throw new IOException();
        Uri old = selected();
        resolver.takePersistableUriPermission(uri, READ);
        if (!canRead(uri)) throw new IOException();
        if (!selection.edit().putString("root", uri.toString()).commit()) {
            if (!uri.equals(old)) resolver.releasePersistableUriPermission(uri, READ);
            throw new IOException();
        }
        if (old != null && !old.equals(uri) && canRead(old)) {
            try {
                resolver.releasePersistableUriPermission(old, READ);
            } catch (SecurityException ignored) { /* Already revoked. */ }
        }
    }

    public void forget() {
        Uri old = selected();
        if (old != null && canRead(old)) {
            resolver.releasePersistableUriPermission(old, READ);
        }
        selection.edit().remove("root").apply();
    }

    public static final class Entry {
        public final Uri uri;
        public final boolean directory;
        public final boolean empty;
        public final long size;

        Entry(Uri uri, boolean directory, long size) {
            this.uri = uri;
            this.directory = directory;
            this.empty = size == 0;
            this.size = size;
        }
    }

    public void copy(Entry entry, File destination) throws IOException {
        try (InputStream input = resolver.openInputStream(entry.uri)) {
            if (input == null) throw new IOException();
            long copied = Files.copy(input, destination.toPath());
            if (entry.size >= 0 && copied != entry.size) throw new IOException();
        }
    }

    public Map<String, Entry> children(Uri tree, Uri parent) throws IOException {
        if (isLocalTree(tree)) {
            if (!canRead(tree)) throw new SecurityException();
            return localChildren(parent);
        }
        String id = parent == null ? DocumentsContract.getTreeDocumentId(tree)
                : DocumentsContract.getDocumentId(parent);
        Uri listing = DocumentsContract.buildChildDocumentsUriUsingTree(tree, id);
        String[] fields = { Document.COLUMN_DISPLAY_NAME, Document.COLUMN_DOCUMENT_ID,
                Document.COLUMN_MIME_TYPE, Document.COLUMN_SIZE };
        Map<String, Entry> entries = new HashMap<>();
        try (Cursor rows = resolver.query(listing, fields, null, null, null)) {
            if (rows == null || rows.getExtras().getBoolean(DocumentsContract.EXTRA_LOADING)
                    || rows.getExtras().containsKey(DocumentsContract.EXTRA_ERROR)) throw new IOException();
            while (rows.moveToNext()) {
                if (Thread.currentThread().isInterrupted()) throw new IOException();
                Uri child = DocumentsContract.buildDocumentUriUsingTree(tree, rows.getString(1));
                String name = rows.getString(0);
                if (name == null || entries.put(name, new Entry(child,
                        Document.MIME_TYPE_DIR.equals(rows.getString(2)),
                        rows.isNull(3) ? -1 : rows.getLong(3))) != null) throw new IOException();
            }
        }
        return entries;
    }
}
