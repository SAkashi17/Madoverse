// Madoverse's phone app for the stereo mode (SPEC 2.4, 3.3, F62): the camera image with a sight, the markers'
// corners to the Window, and the Window's guidance and clears.
import SwiftUI

@main
struct MadoversePhoneApp: App {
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
