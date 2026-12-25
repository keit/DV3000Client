// DV3K Client for macOS: a SwiftUI front end on the same C++ core as the
// Linux Qt app (DextraClient, VocoderPipeline, serialDV), reached through
// the DV3KSession facade.

import AppKit
import SwiftUI

final class AppDelegate: NSObject, NSApplicationDelegate {
    var model: AppModel?

    func applicationDidFinishLaunching(_ notification: Notification) {
        // Launched as a bare executable (swift run, or from Terminal), the
        // app isn't a regular foreground app until it says so.
        NSApp.setActivationPolicy(.regular)
        NSApp.activate()
    }

    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool { true }

    func applicationWillTerminate(_ notification: Notification) {
        MainActor.assumeIsolated { model?.shutdown() }
    }
}

@main
struct DV3KClientApp: App {
    @NSApplicationDelegateAdaptor(AppDelegate.self) private var delegate
    @State private var model: AppModel

    init() {
        LogFile.start() // first, so the whole run is in the log
        _model = State(initialValue: AppModel())
    }

    var body: some Scene {
        Window("DV3K Client", id: "main") {
            ContentView()
                .environment(model)
                .onAppear { delegate.model = model }
        }
        .defaultSize(width: 1240, height: 720)
        .commands {
            CommandGroup(replacing: .appInfo) {
                Button("About DV3K Client") { showAbout() }
            }
            CommandGroup(replacing: .help) {
                Button("Log File Location...") { showLogFileLocation() }
            }
            CommandGroup(after: .newItem) {
                Button("Open Recordings Folder") {
                    let folder = AppModel.recordingsFolder
                    try? FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
                    NSWorkspace.shared.open(folder)
                }
                Divider()
                // The user's own reflector entries (README: "Your own
                // reflector entries"), in the Linux files' formats.
                Button("Open Local Reflectors Folder") {
                    let folder = AppModel.localListsFolder
                    try? FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
                    NSWorkspace.shared.open(folder)
                }
                Button("Reload Local Reflectors") { model.reloadLocalReflectors() }
            }
        }

        Settings {
            SettingsView().environment(model)
        }
    }
}

// The Linux About box's contents, in the standard About panel.
@MainActor
private func showAbout() {
    let credits = NSMutableAttributedString(
        string: "D-Star, DMR and YSF client for the ThumbDV (AMBE-3000).\n\nCopyright © 2026 ZL2MIM\n"
            + "Licensed under the GNU General Public License v3.\n",
        attributes: [.font: NSFont.systemFont(ofSize: NSFont.smallSystemFontSize),
                     .foregroundColor: NSColor.labelColor])
    credits.append(NSAttributedString(
        string: "github.com/keit/DV3000Client",
        attributes: [.font: NSFont.systemFont(ofSize: NSFont.smallSystemFontSize),
                     .link: URL(string: "https://github.com/keit/DV3000Client")!]))
    let centred = NSMutableParagraphStyle()
    centred.alignment = .center
    credits.addAttribute(.paragraphStyle, value: centred, range: NSRange(location: 0, length: credits.length))
    NSApp.orderFrontStandardAboutPanel(options: [.applicationName: "DV3K Client", .credits: credits])
    NSApp.activate()
}

// As on Linux, Help shows where the log is; here it can also show it in Finder.
@MainActor
private func showLogFileLocation() {
    let alert = NSAlert()
    alert.messageText = "Log File Location"
    alert.informativeText = LogFile.url.path
    alert.addButton(withTitle: "OK")
    alert.addButton(withTitle: "Show in Finder")
    if alert.runModal() == .alertSecondButtonReturn {
        NSWorkspace.shared.activateFileViewerSelecting([LogFile.url])
    }
}
