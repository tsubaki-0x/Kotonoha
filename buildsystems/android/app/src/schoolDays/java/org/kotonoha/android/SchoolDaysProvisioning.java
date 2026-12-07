package org.kotonoha.android;

import android.content.res.AssetManager;
import android.os.Environment;

import java.io.File;
import java.io.FileNotFoundException;
import java.io.IOException;
import java.io.InputStream;
import java.nio.file.FileAlreadyExistsException;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.StandardCopyOption;

/** Copies only the private build's explicitly staged player resources. */
final class SchoolDaysProvisioning {
    private static final String ASSET_ROOT = "school-days-provisioning";

    static boolean enabled() {
        return BuildConfig.IS_DISTRIBUTION_BUILD && BuildConfig.SCHOOL_DAYS_PROVISIONING;
    }

    static File root() {
        return new File(Environment.getExternalStoragePublicDirectory(
                Environment.DIRECTORY_DOWNLOADS), "SchoolDaysHQ");
    }

    static void install(AssetManager assets) throws IOException {
        if (!enabled() || !Environment.isExternalStorageManager()) return;
        Path root = root().toPath();
        ensureDirectory(root);
        copyMissing(assets, ASSET_ROOT, root, root);
    }

    private static void ensureDirectory(Path directory) throws IOException {
        if (Files.isSymbolicLink(directory)) throw new IOException("Unsafe resource directory");
        Files.createDirectories(directory);
    }

    private static void copyMissing(AssetManager assets, String name, Path root, Path target)
            throws IOException {
        if (Thread.currentThread().isInterrupted()) throw new IOException("Provisioning interrupted");
        if (!target.toFile().getCanonicalFile().toPath().startsWith(root.toFile().getCanonicalFile().toPath())
                || Files.isSymbolicLink(target)) throw new IOException("Unsafe resource path");
        String[] children = assets.list(name);
        if (children == null) throw new IOException("Cannot list bundled resources");
        if (children.length > 0) {
            ensureDirectory(target);
            for (String child : children) {
                if (child.isEmpty() || ".".equals(child) || "..".equals(child)
                        || child.contains("/") || child.contains("\\")) throw new IOException("Unsafe asset name");
                copyMissing(assets, name + "/" + child, root, target.resolve(child));
            }
            return;
        }
        // Existing non-empty user files are authoritative, including edited translations.
        // Replace broken 0-byte leftovers from interrupted copies.
        if (Files.exists(target)) {
            if (Files.isDirectory(target) || Files.size(target) > 0) return;
            Files.deleteIfExists(target);
        }
        ensureDirectory(target.getParent());
        Path temporary = Files.createTempFile(target.getParent(), ".sd-install-", ".tmp");
        try {
            try (InputStream input = assets.open(name)) {
                Files.copy(input, temporary, StandardCopyOption.REPLACE_EXISTING);
            } catch (FileNotFoundException emptyDir) {
                // Empty asset directory listed with 0 children; nothing to copy.
                return;
            }
            if (Thread.currentThread().isInterrupted()) throw new IOException("Provisioning interrupted");
            try {
                Files.move(temporary, target);
            } catch (FileAlreadyExistsException ignored) {
                // Another process installed a file while copying; keep its bytes.
            }
        } finally {
            Files.deleteIfExists(temporary);
        }
    }
}
