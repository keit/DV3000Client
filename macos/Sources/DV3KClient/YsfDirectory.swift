import DV3KCore
import Foundation
import Observation

// One YSF reflector from Pi-Star's YSF_Hosts.txt.
struct YsfReflector: Identifiable, Hashable, Sendable {
    let number: String // 5 digits, e.g. "03073"
    let name: String   // e.g. "US-YSF03073"
    let description: String
    let host: String
    let port: Int
    var id: String { name }
}

// The YSF reflector list, as the Linux YSF tab keeps it: cached in
// ~/Library/Caches/DV3KClient/ysf_hosts.txt and fetched again once a day
// (plain HTTP from www.pistar.uk, through the core's own client).
@MainActor
@Observable
final class YsfDirectory {
    // The directory, and the user's own ysf_reflectors.txt entries, which
    // replace the directory's of the same name and add any others (Linux).
    // The merged list is kept, not computed: views read it on every redraw.
    private var directory: [YsfReflector] = [] { didSet { merge() } }
    private var local: [YsfReflector] = [] { didSet { merge() } }
    private(set) var reflectors: [YsfReflector] = []

    private func merge() {
        let names = Set(local.map { $0.name.uppercased() })
        reflectors = (local + directory.filter { !names.contains($0.name.uppercased()) }).sorted { $0.name < $1.name }
    }
    private(set) var status = "Loading YSF reflectors…"

    init() {
        loadLocal()
        load()
    }

    // Read at launch, and again from File › Reload Local Reflectors.
    func loadLocal() {
        let url = AppModel.localListsFolder.appendingPathComponent("ysf_reflectors.txt")
        guard let text = try? String(contentsOf: url, encoding: .utf8) else {
            local = []
            return
        }
        local = Self.parse(text).map {
            YsfReflector(number: $0.number, name: $0.name,
                         description: $0.description.isEmpty ? "(ysf_reflectors.txt)"
                                                             : "\($0.description) (ysf_reflectors.txt)",
                         host: $0.host, port: $0.port)
        }
        fputs("ysf reflectors: \(local.count) from \(url.path)\n", stderr)
    }

    func reflector(named name: String) -> YsfReflector? { reflectors.first { $0.name == name } }

    private static var cacheURL: URL {
        let dir = FileManager.default.urls(for: .cachesDirectory, in: .userDomainMask)[0]
            .appendingPathComponent("DV3KClient", isDirectory: true)
        try? FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        return dir.appendingPathComponent("ysf_hosts.txt")
    }

    private func load() {
        let url = Self.cacheURL
        if let cached = try? String(contentsOf: url, encoding: .utf8) {
            directory = Self.parse(cached)
            status = "\(reflectors.count) YSF reflectors"
        }
        let modified = (try? url.resourceValues(forKeys: [.contentModificationDateKey]))?.contentModificationDate
        guard Date().timeIntervalSince(modified ?? .distantPast) > 24 * 60 * 60 else { return }
        Task {
            let (text, error) = await Task.detached {
                var error = std.string()
                let text = String(DV3KSession.fetchYsfReflectors(&error))
                return (text, String(error))
            }.value
            let list = Self.parse(text)
            if error.isEmpty, !list.isEmpty {
                try? text.write(to: url, atomically: true, encoding: .utf8)
                directory = list
                status = "\(reflectors.count) YSF reflectors"
            } else if directory.isEmpty {
                status = "Reflector list: \(error)"
            } else {
                status = "\(reflectors.count) YSF reflectors (cached; \(error))"
            }
        }
    }

    // "id;name;description;host;port;" lines ('#' starts a comment), sorted
    // by name; a name listed twice keeps its first entry.
    nonisolated static func parse(_ text: String) -> [YsfReflector] {
        var seen = Set<String>()
        return text.split(whereSeparator: \.isNewline).compactMap { line -> YsfReflector? in
            guard !line.hasPrefix("#") else { return nil }
            let f = line.split(separator: ";", omittingEmptySubsequences: false).map(String.init)
            guard f.count >= 5, !f[1].isEmpty, !f[3].isEmpty, seen.insert(f[1]).inserted else { return nil }
            let port = Int(f[4]) ?? 0
            return YsfReflector(number: f[0], name: f[1], description: f[2], host: f[3], port: port > 0 ? port : 42000)
        }.sorted { $0.name < $1.name }
    }
}
