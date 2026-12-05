// Copyright 2026 Kotonoha contributors. SPDX-License-Identifier: MIT
import Foundation

/// DIST-only idempotent first-run provisioning into Documents/SchoolDaysHQ/
/// (visible in the iOS Files app). Mirrors Android SchoolDaysProvisioning.java:
/// copies ONLY missing approved files using atomic temporary writes, never
/// overwriting existing user translations, Packs, configs or saves.
enum SchoolDaysIOSProvisioning {
    static var isDistributionBuild: Bool {
        #if KOTONOHA_DISTRIBUTION_BUILD
        return true
        #else
        return false
        #endif
    }

    static var defaultRootURL: URL {
        let docs = FileManager.default.urls(for: .documentDirectory, in: .userDomainMask).first!
        return docs.appendingPathComponent("SchoolDaysHQ", isDirectory: true)
    }

    static var bundledProvisioningURL: URL? {
        guard let resourceURL = Bundle.main.resourceURL else { return nil }
        let dir = resourceURL.appendingPathComponent("school-days-provisioning", isDirectory: true)
        var isDir: ObjCBool = false
        guard FileManager.default.fileExists(atPath: dir.path, isDirectory: &isDir), isDir.boolValue else {
            return nil
        }
        return dir
    }

    static var enabled: Bool {
        isDistributionBuild && bundledProvisioningURL != nil
    }

    /// Ensures Documents/SchoolDaysHQ exists and installs only missing bundled
    /// DIST files (game-assets/ and translations/) via temporary writes.
    static func installMissingIfEnabled() throws {
        guard enabled, let sourceRoot = bundledProvisioningURL else { return }
        try copyMissingTree(from: sourceRoot, to: defaultRootURL)
    }

    static func copyMissingTree(from sourceRoot: URL, to destRoot: URL) throws {
        try FileManager.default.createDirectory(at: destRoot, withIntermediateDirectories: true)
        try copyMissingRecursive(from: sourceRoot, to: destRoot, canonicalRoot: destRoot.standardizedFileURL)
    }

    private static func copyMissingRecursive(from source: URL, to target: URL, canonicalRoot: URL) throws {
        let fm = FileManager.default
        let resolvedTarget = target.standardizedFileURL
        guard resolvedTarget.path == canonicalRoot.path ||
              resolvedTarget.path.hasPrefix(canonicalRoot.path + "/") else {
            throw NSError(domain: "SchoolDaysIOSProvisioning", code: 1,
                          userInfo: [NSLocalizedDescriptionKey: "Unsafe provisioning path"])
        }
        var isDir: ObjCBool = false
        guard fm.fileExists(atPath: source.path, isDirectory: &isDir) else { return }
        if isDir.boolValue {
            try fm.createDirectory(at: target, withIntermediateDirectories: true)
            let children = try fm.contentsOfDirectory(at: source, includingPropertiesForKeys: nil)
            for child in children {
                let name = child.lastPathComponent
                if name.isEmpty || name == "." || name == ".." || name.contains("/") || name.contains("\\") {
                    continue
                }
                try copyMissingRecursive(
                    from: child,
                    to: target.appendingPathComponent(name),
                    canonicalRoot: canonicalRoot
                )
            }
            return
        }
        // Existing user files (including edited translations) remain authoritative.
        if fm.fileExists(atPath: target.path) { return }
        try fm.createDirectory(at: target.deletingLastPathComponent(), withIntermediateDirectories: true)
        let tmp = target.deletingLastPathComponent()
            .appendingPathComponent(".sd-install-\(UUID().uuidString).tmp")
        defer { try? fm.removeItem(at: tmp) }
        try fm.copyItem(at: source, to: tmp)
        do {
            try fm.moveItem(at: tmp, to: target)
        } catch CocoaError.fileWriteFileExists {
            // Preserve file created concurrently.
        }
    }
}
