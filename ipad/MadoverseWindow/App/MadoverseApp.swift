// Madoverse on iPhone and iPad (SPEC 2.4, 3.3; the user's decisions of 2026-10-27): the home is a globe of the scenes;
// the window mode draws a landscape the Mac makes for the eye the front camera finds (ARKit face tracking, Metal), on
// the device by itself; the stereo mode's eye is the phone app (the back camera on the markers of the Mac's three
// screens, the link to the Mac, the trick-art game), built into the same app.
import SwiftUI
import UIKit

@main
struct MadoverseApp: App {
    @UIApplicationDelegateAdaptor(OrientationLock.self) private var orientation
    @State private var model = WindowModel()
    @Environment(\.scenePhase) private var scenePhase

    var body: some Scene {
        WindowGroup {
            RootView(model: model)
                .onChange(of: scenePhase, initial: true) { _, phase in
                    if phase == .active { model.becameActive() } else if phase == .background { model.becameInactive() }
                }
        }
    }
}

/// Holds the screen's orientation while the eye is open (the eye is portrait only, as the phone app was); otherwise the
/// Info.plist's (an iPad turns any way, an iPhone stays upright).
final class OrientationLock: NSObject, UIApplicationDelegate {
    private static var mask: UIInterfaceOrientationMask?

    func application(_ application: UIApplication, supportedInterfaceOrientationsFor window: UIWindow?) -> UIInterfaceOrientationMask {
        OrientationLock.mask ?? (UIDevice.current.userInterfaceIdiom == .pad ? .all : .portrait)
    }

    static func hold(_ m: UIInterfaceOrientationMask?) {
        mask = m
        for case let scene as UIWindowScene in UIApplication.shared.connectedScenes {
            scene.keyWindow?.rootViewController?.setNeedsUpdateOfSupportedInterfaceOrientations()
            if let m { scene.requestGeometryUpdate(.iOS(interfaceOrientations: m)) }
        }
    }
}
