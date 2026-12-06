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
    @State private var model = AppModel()

    var body: some Scene {
        Window("DV3K Client", id: "main") {
            ContentView()
                .environment(model)
                .onAppear { delegate.model = model }
        }
        .defaultSize(width: 900, height: 640)
        .commands {
            CommandGroup(after: .newItem) {
                Button("Open Recordings Folder") {
                    let folder = AppModel.recordingsFolder
                    try? FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
                    NSWorkspace.shared.open(folder)
                }
            }
        }

        Settings {
            SettingsView().environment(model)
        }
    }
}
