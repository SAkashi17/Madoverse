// Madoverse's window mode on its own on an iPad (SPEC 2.4, 3.3; the user's decision of 2026-10-27): the iPad's screen is
// the window, its front camera finds the viewer's eye (ARKit face tracking), and the landscapes the Mac makes for the
// window mode are drawn for that eye with Metal, with their rain, drops on the glass and sound.
import SwiftUI

@main
struct MadoverseWindowApp: App {
    @State private var model = AppModel()
    @Environment(\.scenePhase) private var scenePhase

    var body: some Scene {
        WindowGroup {
            ContentView(model: model)
                .onChange(of: scenePhase, initial: true) { _, phase in
                    if phase == .active { model.becameActive() } else if phase == .background { model.becameInactive() }
                }
        }
    }
}
