package org.kotonoha.android;

import android.content.Context;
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
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.Collections;
import java.util.HashMap;
import java.util.HashSet;
import java.util.Locale;
import java.util.Map;
import java.util.Set;

/** Copies only the private build's explicitly staged player resources. */
final class SchoolDaysProvisioning {
    private static final String ASSET_ROOT = "school-days-provisioning";

    /**
     * Exact SHA-256 hashes of untouched official v1.0.0 / v1.0.1 translation files
     * superseded by v1.0.2. Existing files matching one of these hashes are upgraded
     * atomically; any user-edited file (different hash) is strictly preserved.
     */
    static final Map<String, Set<String>> SUPERSEDED_OFFICIAL_SHA256 = buildSupersededTable();

    private static Map<String, Set<String>> buildSupersededTable() {
        Map<String, Set<String>> table = new HashMap<>();
        addSuperseded(table, "translations/jsons/pt-BR.json",
                "b4c02bc83f377df48bb9ef142be076e434b313153ffc621ffdc3962b21325833");
        addSuperseded(table, "translations/jsons/zh-CN.json",
                "040010c4dcbf5961f6e53c122870790c7064cd2acc8d49473c9eee292b8d2a23");
        addSuperseded(table, "translations/jsons/ru.json",
                "9690e362d898eb15470540a903274b1c349485df13924ee811a82a1e5e11b912");
        addSuperseded(table, "translations/jsons/es.json",
                "17f0db1490f97e84e1a83001ee50feee3d82f19749b3625c2f49eaf0fba8495a");
        addSuperseded(table, "translations/scripts/Script - Brazilian.GPK",
                "e0b8c9d366736d2b2f5cc6df43332bfae4c24330d0e466c7fac1ea41fd701d84");
        addSuperseded(table, "translations/scripts/Script - chinese-compatible.GPK",
                "355bf7ead91f41f4f768f3392e18e5650bb22569a456bfa00a8c5f96ce401514");
        addSuperseded(table, "translations/scripts/Script - Russian.GPK",
                "1f67dda936ffec15b5543b1578b2c79b6666371a21765273f864a5c6eaba8394");
        addSuperseded(table, "translations/scripts/Script - Spanish.GPK",
                "082fcc35c37d20d56d840dbf29dd808801625a6951f819537193e23fd0daa5af");
        return Collections.unmodifiableMap(table);
    }

    private static void addSuperseded(Map<String, Set<String>> table, String relativePath, String... hashes) {
        Set<String> set = new HashSet<>();
        for (String hash : hashes) {
            set.add(hash.toLowerCase(Locale.ROOT));
        }
        table.put(relativePath, Collections.unmodifiableSet(set));
    }

    static boolean enabled() {
        return BuildConfig.IS_DISTRIBUTION_BUILD && BuildConfig.SCHOOL_DAYS_PROVISIONING;
    }

    static File root() {
        return new File(Environment.getExternalStoragePublicDirectory(
                Environment.DIRECTORY_DOWNLOADS), "SchoolDaysHQ");
    }

    static void install(Context context, AssetManager assets) throws IOException {
        if (!enabled() || !DocumentTree.hasExternalStorageAccess(context)) return;
        Path root = root().toPath();
        ensureDirectory(root);
        copyMissing(assets, ASSET_ROOT, "", root, root);
    }

    private static void ensureDirectory(Path directory) throws IOException {
        if (Files.isSymbolicLink(directory)) throw new IOException("Unsafe resource directory");
        Files.createDirectories(directory);
    }

    static boolean shouldReplaceExisting(Path target, String relativePath,
            Map<String, Set<String>> superseded) throws IOException {
        if (!Files.exists(target)) return false;
        if (Files.isDirectory(target)) return false;
        // Replace broken 0-byte leftovers from interrupted copies.
        if (Files.size(target) == 0) return true;
        Set<String> knownOld = superseded.get(relativePath);
        if (knownOld == null || knownOld.isEmpty()) return false;
        return knownOld.contains(sha256Hex(target));
    }

    static String sha256Hex(Path target) throws IOException {
        MessageDigest digest;
        try {
            digest = MessageDigest.getInstance("SHA-256");
        } catch (NoSuchAlgorithmException e) {
            throw new IOException("SHA-256 unavailable", e);
        }
        byte[] buffer = new byte[65536];
        try (InputStream input = Files.newInputStream(target)) {
            int read;
            while ((read = input.read(buffer)) != -1) {
                digest.update(buffer, 0, read);
            }
        }
        byte[] hash = digest.digest();
        StringBuilder hex = new StringBuilder(hash.length * 2);
        for (byte b : hash) {
            hex.append(Character.forDigit((b >>> 4) & 0xF, 16));
            hex.append(Character.forDigit(b & 0xF, 16));
        }
        return hex.toString();
    }

    private static void copyMissing(AssetManager assets, String name, String relativePath,
            Path root, Path target) throws IOException {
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
                String childRel = relativePath.isEmpty() ? child : relativePath + "/" + child;
                copyMissing(assets, name + "/" + child, childRel, root, target.resolve(child));
            }
            return;
        }
        // Existing non-empty user files are authoritative, including edited translations.
        // Upgrade only 0-byte leftovers or exact untouched official files from prior releases.
        boolean replacing = false;
        if (Files.exists(target)) {
            if (!shouldReplaceExisting(target, relativePath, SUPERSEDED_OFFICIAL_SHA256)) {
                return;
            }
            replacing = true;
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
            if (replacing) {
                Files.move(temporary, target, StandardCopyOption.REPLACE_EXISTING);
            } else {
                try {
                    Files.move(temporary, target);
                } catch (FileAlreadyExistsException ignored) {
                    // Another process installed a file while copying; keep its bytes.
                }
            }
        } finally {
            Files.deleteIfExists(temporary);
        }
    }
}
