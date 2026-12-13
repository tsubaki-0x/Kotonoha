// Copyright 2026 Kotonoha contributors. SPDX-License-Identifier: MIT
import CryptoKit
import Foundation

/// DIST-only idempotent first-run provisioning into Documents/SchoolDaysHQ/
/// (visible in the iOS Files app). Mirrors Android SchoolDaysProvisioning.java:
/// copies missing approved files and atomically upgrades exact untouched official
/// translation files from prior releases (matched by SHA-256), while strictly
/// preserving user-edited translations, Packs, configs and saves.
enum SchoolDaysIOSProvisioning {
    /// Exact SHA-256 hashes of untouched official v1.0.0 / v1.0.1 translation files
    /// superseded by v1.0.2.
    static let supersededOfficialSha256: [String: Set<String>] = [
        "translations/jsons/pt-BR.json": [
            "b4c02bc83f377df48bb9ef142be076e434b313153ffc621ffdc3962b21325833"
        ],
        "translations/jsons/zh-CN.json": [
            "040010c4dcbf5961f6e53c122870790c7064cd2acc8d49473c9eee292b8d2a23"
        ],
        "translations/jsons/ru.json": [
            "9690e362d898eb15470540a903274b1c349485df13924ee811a82a1e5e11b912"
        ],
        "translations/jsons/es.json": [
            "17f0db1490f97e84e1a83001ee50feee3d82f19749b3625c2f49eaf0fba8495a"
        ],
        "translations/scripts/Script - Brazilian.GPK": [
            "e0b8c9d366736d2b2f5cc6df43332bfae4c24330d0e466c7fac1ea41fd701d84"
        ],
        "translations/scripts/Script - chinese-compatible.GPK": [
            "355bf7ead91f41f4f768f3392e18e5650bb22569a456bfa00a8c5f96ce401514"
        ],
        "translations/scripts/Script - Russian.GPK": [
            "1f67dda936ffec15b5543b1578b2c79b6666371a21765273f864a5c6eaba8394"
        ],
        "translations/scripts/Script - Spanish.GPK": [
            "082fcc35c37d20d56d840dbf29dd808801625a6951f819537193e23fd0daa5af"
        ],
    ]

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

    /// Ensures Documents/SchoolDaysHQ exists and installs missing or superseded
    /// official bundled DIST files (game-assets/ and translations/) atomically.
    static func installMissingIfEnabled() throws {
        guard enabled, let sourceRoot = bundledProvisioningURL else { return }
        try copyMissingTree(from: sourceRoot, to: defaultRootURL)
    }

    static func copyMissingTree(
        from sourceRoot: URL,
        to destRoot: URL,
        supersededHashes: [String: Set<String>] = supersededOfficialSha256
    ) throws {
        try FileManager.default.createDirectory(at: destRoot, withIntermediateDirectories: true)
        try copyMissingRecursive(
            from: sourceRoot,
            to: destRoot,
            relativePath: "",
            canonicalRoot: destRoot.standardizedFileURL,
            supersededHashes: supersededHashes
        )
    }

    static func sha256Hex(of fileURL: URL) throws -> String {
        let handle = try FileHandle(forReadingFrom: fileURL)
        defer { try? handle.close() }
        var hasher = SHA256()
        while true {
            let chunk = try handle.read(upToCount: 65536) ?? Data()
            if chunk.isEmpty { break }
            hasher.update(data: chunk)
        }
        return hasher.finalize().map { String(format: "%02x", $0) }.joined()
    }

    private static func shouldReplaceExisting(
        at target: URL,
        relativePath: String,
        supersededHashes: [String: Set<String>]
    ) throws -> Bool {
        let fm = FileManager.default
        var isDir: ObjCBool = false
        guard fm.fileExists(atPath: target.path, isDirectory: &isDir), !isDir.boolValue else {
            return false
        }
        if let attrs = try? fm.attributesOfItem(atPath: target.path),
           let size = attrs[.size] as? NSNumber,
           size.int64Value == 0 {
            return true
        }
        guard let knownOld = supersededHashes[relativePath], !knownOld.isEmpty else {
            return false
        }
        let currentHash = try sha256Hex(of: target)
        return knownOld.contains(currentHash)
    }

    private static func copyMissingRecursive(
        from source: URL,
        to target: URL,
        relativePath: String,
        canonicalRoot: URL,
        supersededHashes: [String: Set<String>]
    ) throws {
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
                let childRel = relativePath.isEmpty ? name : "\(relativePath)/\(name)"
                try copyMissingRecursive(
                    from: child,
                    to: target.appendingPathComponent(name),
                    relativePath: childRel,
                    canonicalRoot: canonicalRoot,
                    supersededHashes: supersededHashes
                )
            }
            return
        }
        // Existing user files (including edited translations) remain authoritative.
        // Only 0-byte leftovers or exact untouched official prior-release files are upgraded.
        var replacing = false
        if fm.fileExists(atPath: target.path) {
            guard try shouldReplaceExisting(at: target, relativePath: relativePath, supersededHashes: supersededHashes) else {
                return
            }
            replacing = true
        }
        try fm.createDirectory(at: target.deletingLastPathComponent(), withIntermediateDirectories: true)
        let tmp = target.deletingLastPathComponent()
            .appendingPathComponent(".sd-install-\(UUID().uuidString).tmp")
        defer { try? fm.removeItem(at: tmp) }
        try fm.copyItem(at: source, to: tmp)
        if replacing {
            _ = try fm.replaceItemAt(target, withItemAt: tmp)
        } else {
            do {
                try fm.moveItem(at: tmp, to: target)
            } catch CocoaError.fileWriteFileExists {
                // Preserve file created concurrently.
            }
        }
    }
}
