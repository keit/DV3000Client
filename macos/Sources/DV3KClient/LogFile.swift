import Foundation

// The log file, as on Linux (src/gui/filelogging.cpp): stderr is copied
// into it, so every fprintf(stderr, ...) in the C++ core and serialDV ends
// up there next to the app's own lines, each stamped with the time. A
// terminal the app was started from still gets the output unchanged.
//
// It lives in ~/Library/Logs/DV3K Client, where Console.app finds it.
// Appended to, with a marker at each start, so the log of a run that went
// wrong survives the relaunch after it.
enum LogFile {
    static var url: URL {
        FileManager.default.urls(for: .libraryDirectory, in: .userDomainMask)[0]
            .appendingPathComponent("Logs/DV3K Client/dv3kclient.log")
    }

    // Call once, first thing at launch.
    static func start() {
        let url = Self.url
        try? FileManager.default.createDirectory(at: url.deletingLastPathComponent(), withIntermediateDirectories: true)
        guard let file = fopen(url.path, "a") else { return }
        fputs("\n===== dv3kclient started \(timestamp()) =====\n", file)
        fflush(file)

        var fds: [Int32] = [0, 0]
        let original = dup(STDERR_FILENO)
        guard pipe(&fds) == 0, original >= 0, dup2(fds[1], STDERR_FILENO) >= 0 else {
            fclose(file)
            return
        }
        close(fds[1])
        setvbuf(stderr, nil, _IONBF, 0) // each line reaches the file as it's written

        let reader = fds[0]
        nonisolated(unsafe) let logFile = file // only the thread below writes to it from here on
        // Detached for the life of the process: read() returns 0 once fd 2
        // closes at exit.
        Thread.detachNewThread {
            var pending = Data()
            var buffer = [UInt8](repeating: 0, count: 4096)
            while true {
                let n = read(reader, &buffer, buffer.count)
                if n <= 0 { break }
                _ = write(original, buffer, n) // the terminal, if there is one
                pending.append(contentsOf: buffer[0 ..< n])
                while let newline = pending.firstIndex(of: UInt8(ascii: "\n")) {
                    let line = String(decoding: pending[pending.startIndex ..< newline], as: UTF8.self)
                    pending.removeSubrange(pending.startIndex ... newline)
                    fputs("\(timestamp()) \(line)\n", logFile)
                }
                fflush(logFile)
            }
        }
    }

    // "2026-12-24 21:03:50.123", like the Linux log.
    private static let formatter: DateFormatter = {
        let f = DateFormatter()
        f.dateFormat = "yyyy-MM-dd HH:mm:ss.SSS"
        return f
    }()

    private static func timestamp() -> String { formatter.string(from: Date()) }
}
