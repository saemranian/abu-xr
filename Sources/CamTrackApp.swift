import SwiftUI

@main
struct AbuXRApp: App {
    @StateObject private var coordinator = AbuXRSessionCoordinator()
    @StateObject private var locationManager = LocationManager()
    @StateObject private var trackingManager = MotionAndTrackingManager()
    @StateObject private var sceneController = AbuXRSceneController()

    var body: some Scene {
        WindowGroup {
            ContentView(
                coordinator: coordinator,
                locationManager: locationManager,
                trackingManager: trackingManager,
                sceneController: sceneController
            )
            .onOpenURL { url in
                coordinator.handleIncomingURL(url, trackingManager: trackingManager)
            }
            .onContinueUserActivity(NSUserActivityTypeBrowsingWeb) { activity in
                if let url = activity.webpageURL {
                    coordinator.handleIncomingURL(url, trackingManager: trackingManager)
                }
            }
        }
    }
}
