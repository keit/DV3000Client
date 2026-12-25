import DV3KCore
import Foundation
import Observation

struct Talkgroup: Hashable, Sendable {
    let id: Int
    let name: String
    // "91 — World-wide", as on Linux.
    var text: String { "\(id) — \(name)" }
}

struct BrandMeisterMaster: Hashable, Sendable {
    let id: Int
    let country: String
    var host: String { "\(id).master.brandmeister.network" }
    var label: String { "\(country) \(id)" } // "AU 5051", as on Linux
}

// The Linux app's DMR directories, cached in ~/Library/Caches/DV3KClient
// and fetched again once a day:
//  - BrandMeister talkgroups (api.brandmeister.network/v2/talkgroup), for
//    the talkgroup box and names in Last Heard;
//  - DMR ID -> callsign (xlxapi.rlx.lu/api/exportdmr.php, ~330k lines),
//    since the protocol carries only numbers;
//  - BrandMeister masters (api.brandmeister.network/v2/master), for
//    Settings' server list.
@MainActor
@Observable
final class DmrDirectory {
    private(set) var talkgroups: [Talkgroup] = DmrDirectory.fallback
    private(set) var masters: [BrandMeisterMaster] = []
    // Observed, so favourites and Last Heard drawn before a list loads
    // pick up the names when it does.
    private var talkgroupNames: [Int: String] = [:]
    private var callsigns: [Int: String] = [:]
    private(set) var talkgroupStatus = ""

    // Enough to search before the first fetch lands, as on Linux.
    private static let fallback: [Talkgroup] = [
        .init(id: 1, name: "Local"), .init(id: 2, name: "Cluster"), .init(id: 8, name: "Regional"),
        .init(id: 9, name: "Local"), .init(id: 91, name: "World-wide"), .init(id: 92, name: "Europe"),
        .init(id: 93, name: "North America"), .init(id: 94, name: "Asia, Middle East"),
        .init(id: 95, name: "Australia, New Zealand"), .init(id: 98, name: "Radio Test"),
    ]

    private static let oneDay: TimeInterval = 24 * 60 * 60

    init() {
        talkgroupNames = Dictionary(talkgroups.map { ($0.id, $0.name) }, uniquingKeysWith: { a, _ in a })
        load()
    }

    func talkgroupName(_ id: Int) -> String? { talkgroupNames[id] }

    // "91 — World-wide", or just "91" when it isn't listed.
    func talkgroupText(_ id: Int) -> String {
        talkgroupNames[id].map { "\(id) — \($0)" } ?? "\(id)"
    }

    func callsign(_ id: Int) -> String? { callsigns[id] }

    // "ZL2MIM (5300123)" for Last Heard, or the number alone, as on Linux.
    func callsignText(_ id: Int) -> String {
        callsigns[id].map { "\($0) (\(id))" } ?? "\(id)"
    }

    // MARK: Loading

    private func load() {
        Task {
            if let body = await Self.cachedOrFetched("talkgroups.json", "api.brandmeister.network", "/v2/talkgroup"),
               let list = Self.parseTalkgroups(body), !list.isEmpty {
                talkgroups = list
                talkgroupNames = Dictionary(list.map { ($0.id, $0.name) }, uniquingKeysWith: { a, _ in a })
            } else {
                talkgroupStatus = "Talkgroup list unavailable (showing built-in list only)"
            }
        }
        Task {
            if let body = await Self.cachedOrFetched("masters.json", "api.brandmeister.network", "/v2/master"),
               let list = Self.parseMasters(body) {
                masters = list
            }
        }
        Task {
            if let body = await Self.cachedOrFetched("dmr_ids.txt", "xlxapi.rlx.lu", "/api/exportdmr.php") {
                callsigns = await Task.detached { Self.parseDmrIds(body) }.value
            }
        }
    }

    private static var cacheDir: URL {
        let dir = FileManager.default.urls(for: .cachesDirectory, in: .userDomainMask)[0]
            .appendingPathComponent("DV3KClient", isDirectory: true)
        try? FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        return dir
    }

    // The cached copy if it's under a day old; otherwise a fresh fetch
    // (cached on success), falling back to a stale cache when offline.
    private static func cachedOrFetched(_ name: String, _ host: String, _ path: String) async -> Data? {
        let url = cacheDir.appendingPathComponent(name)
        let cached = try? Data(contentsOf: url)
        if let cached,
           let modified = try? url.resourceValues(forKeys: [.contentModificationDateKey]).contentModificationDate,
           Date().timeIntervalSince(modified) < oneDay {
            return cached
        }
        let (body, error) = await Task.detached { () -> (Data, String) in
            var error = std.string()
            let body = DV3KSession.httpGet(std.string(host), std.string(path), &error)
            return (Data(String(body).utf8), String(error))
        }.value
        guard error.isEmpty, !body.isEmpty else {
            fputs("dmr directory: \(host)\(path): \(error)\n", stderr)
            return cached
        }
        try? body.write(to: url, options: .atomic)
        return body
    }

    // {"91":"World-wide", ...}
    nonisolated private static func parseTalkgroups(_ body: Data) -> [Talkgroup]? {
        guard let object = try? JSONSerialization.jsonObject(with: body) as? [String: Any] else { return nil }
        return object.compactMap { key, value in
            guard let id = Int(key), let name = value as? String else { return nil }
            return Talkgroup(id: id, name: name)
        }.sorted { $0.id < $1.id }
    }

    // [{"id":5051,"country":"AU",...}, ...], sorted by country then id.
    nonisolated private static func parseMasters(_ body: Data) -> [BrandMeisterMaster]? {
        guard let array = try? JSONSerialization.jsonObject(with: body) as? [[String: Any]] else { return nil }
        return array.compactMap { o in
            guard let id = o["id"] as? Int, id > 0 else { return nil }
            return BrandMeisterMaster(id: id, country: o["country"] as? String ?? "")
        }.sorted { ($0.country, $0.id) < ($1.country, $1.id) }
    }

    // "id;callsign;" per line.
    nonisolated private static func parseDmrIds(_ body: Data) -> [Int: String] {
        var out: [Int: String] = [:]
        out.reserveCapacity(350_000)
        for line in String(decoding: body, as: UTF8.self).split(separator: "\n") {
            let fields = line.split(separator: ";", maxSplits: 2, omittingEmptySubsequences: false)
            guard fields.count >= 2, let id = Int(fields[0]), !fields[1].isEmpty else { continue }
            out[id] = String(fields[1])
        }
        return out
    }
}
