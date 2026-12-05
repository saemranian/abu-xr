import SwiftUI

struct ContentView: View {
    @ObservedObject var coordinator: AbuXRSessionCoordinator
    @ObservedObject var locationManager: LocationManager
    @ObservedObject var trackingManager: MotionAndTrackingManager
    @ObservedObject var sceneController: AbuXRSceneController

    @State private var requestedPermissions = false

    init(
        coordinator: AbuXRSessionCoordinator,
        locationManager: LocationManager,
        trackingManager: MotionAndTrackingManager,
        sceneController: AbuXRSceneController
    ) {
        self.coordinator = coordinator
        self.locationManager = locationManager
        self.trackingManager = trackingManager
        self.sceneController = sceneController

        let appearance = UITabBarAppearance()
        appearance.configureWithOpaqueBackground()
        appearance.backgroundColor = UIColor(red: 0.067, green: 0.067, blue: 0.075, alpha: 1.0) // #111113
        appearance.shadowColor = UIColor(white: 1.0, alpha: 0.08)

        let activeColor = UIColor(red: 0.980, green: 0.980, blue: 0.980, alpha: 1.0) // #FAFAFA
        let inactiveColor = UIColor(red: 0.443, green: 0.443, blue: 0.478, alpha: 1.0) // #71717A

        appearance.stackedLayoutAppearance.selected.iconColor = activeColor
        appearance.stackedLayoutAppearance.selected.titleTextAttributes = [.foregroundColor: activeColor]
        appearance.stackedLayoutAppearance.normal.iconColor = inactiveColor
        appearance.stackedLayoutAppearance.normal.titleTextAttributes = [.foregroundColor: inactiveColor]

        UITabBar.appearance().standardAppearance = appearance
        UITabBar.appearance().scrollEdgeAppearance = appearance
    }

    var body: some View {
        TabView(selection: $coordinator.activeTab) {
            AbuXRARView(
                coordinator: coordinator,
                sceneController: sceneController
            )
            .tabItem {
                Image(systemName: "arkit")
                Text("AR")
            }
            .tag(AbuXRMode.ar)

            DashboardView(
                locationManager: locationManager,
                trackingManager: trackingManager
            )
            .tabItem {
                Image(systemName: "scope")
                Text("Track")
            }
            .tag(AbuXRMode.track)

            UEMonitorView()
                .tabItem {
                    Image(systemName: "rectangle.on.rectangle.angled")
                    Text("Live")
                }
                .tag(AbuXRMode.live)

            SettingsView(
                locationManager: locationManager,
                trackingManager: trackingManager
            )
            .tabItem {
                Image(systemName: "slider.horizontal.3")
                Text("Setup")
            }
            .tag(AbuXRMode.setup)
        }
        .tint(ProTheme.textPrimary)
        .preferredColorScheme(.dark)
        .onChange(of: coordinator.activeTab) { nextTab in
            coordinator.prepareForTabSwitch(
                nextTab,
                trackingManager: trackingManager,
                sceneController: sceneController
            )
        }
        .onAppear {
            if !requestedPermissions {
                locationManager.requestPermissions()
                requestedPermissions = true
            }
            AbuClockKitBridge.shared.discoverAbuClockMaster(completion: nil)
        }
    }
}

// Global struct to store DSLR calibration and live composite variables in UserDefaults
struct RigSettings {
    static var leverArmX: Double {
        get { UserDefaults.standard.double(forKey: "leverArmX") }
        set { UserDefaults.standard.set(newValue, forKey: "leverArmX") }
    }
    static var leverArmY: Double {
        get { UserDefaults.standard.double(forKey: "leverArmY") }
        set { UserDefaults.standard.set(newValue, forKey: "leverArmY") }
    }
    static var leverArmZ: Double {
        get { UserDefaults.standard.double(forKey: "leverArmZ") }
        set { UserDefaults.standard.set(newValue, forKey: "leverArmZ") }
    }
    static var originOffsetX: Double {
        get { UserDefaults.standard.double(forKey: "originOffsetX") }
        set { UserDefaults.standard.set(newValue, forKey: "originOffsetX") }
    }
    static var originOffsetY: Double {
        get { UserDefaults.standard.double(forKey: "originOffsetY") }
        set { UserDefaults.standard.set(newValue, forKey: "originOffsetY") }
    }
    static var originOffsetZ: Double {
        get { UserDefaults.standard.double(forKey: "originOffsetZ") }
        set { UserDefaults.standard.set(newValue, forKey: "originOffsetZ") }
    }
    static var originOffsetYaw: Double {
        get { UserDefaults.standard.double(forKey: "originOffsetYaw") }
        set { UserDefaults.standard.set(newValue, forKey: "originOffsetYaw") }
    }
    static var captureRate: Double {
        get {
            let rate = UserDefaults.standard.double(forKey: "captureRate")
            return rate == 0 ? 10.0 : rate
        }
        set { UserDefaults.standard.set(newValue, forKey: "captureRate") }
    }
    static var isGPSEnabled: Bool {
        get {
            if UserDefaults.standard.object(forKey: "isGpsEnabled") != nil {
                return UserDefaults.standard.bool(forKey: "isGpsEnabled")
            }
            if UserDefaults.standard.object(forKey: "isGPSEnabled") == nil {
                return true
            }
            return UserDefaults.standard.bool(forKey: "isGPSEnabled")
        }
        set {
            UserDefaults.standard.set(newValue, forKey: "isGPSEnabled")
            UserDefaults.standard.set(newValue, forKey: "isGpsEnabled")
        }
    }
    static var lidarXSign: Double {
        get {
            let val = UserDefaults.standard.double(forKey: "lidarXSign")
            return val == 0 ? 1.0 : val
        }
        set { UserDefaults.standard.set(newValue, forKey: "lidarXSign") }
    }
    static var lidarYSign: Double {
        get {
            let val = UserDefaults.standard.double(forKey: "lidarYSign")
            return val == 0 ? 1.0 : val
        }
        set { UserDefaults.standard.set(newValue, forKey: "lidarYSign") }
    }
    static var lidarZSign: Double {
        get {
            let val = UserDefaults.standard.double(forKey: "lidarZSign")
            return val == 0 ? 1.0 : val
        }
        set { UserDefaults.standard.set(newValue, forKey: "lidarZSign") }
    }
    static var lidarXSource: String {
        get { UserDefaults.standard.string(forKey: "lidarXSource") ?? "X" }
        set { UserDefaults.standard.set(newValue, forKey: "lidarXSource") }
    }
    static var lidarYSource: String {
        get { UserDefaults.standard.string(forKey: "lidarYSource") ?? "Y" }
        set { UserDefaults.standard.set(newValue, forKey: "lidarYSource") }
    }
    static var lidarZSource: String {
        get { UserDefaults.standard.string(forKey: "lidarZSource") ?? "Z" }
        set { UserDefaults.standard.set(newValue, forKey: "lidarZSource") }
    }
    static var selectedLens: String {
        get { UserDefaults.standard.string(forKey: "selectedLens") ?? "Wide" }
        set { UserDefaults.standard.set(newValue, forKey: "selectedLens") }
    }
    static var is4KEnabled: Bool {
        get { UserDefaults.standard.bool(forKey: "is4KEnabled") }
        set { UserDefaults.standard.set(newValue, forKey: "is4KEnabled") }
    }
    static var videoCodec: String {
        get { UserDefaults.standard.string(forKey: "videoCodec") ?? "H.264" }
        set { UserDefaults.standard.set(newValue, forKey: "videoCodec") }
    }
    static var lensDistortionK1: Double {
        get { UserDefaults.standard.double(forKey: "lensDistortionK1") }
        set { UserDefaults.standard.set(newValue, forKey: "lensDistortionK1") }
    }
    static var lensDistortionK2: Double {
        get { UserDefaults.standard.double(forKey: "lensDistortionK2") }
        set { UserDefaults.standard.set(newValue, forKey: "lensDistortionK2") }
    }
    static var ueMonitorURL: String {
        get { UserDefaults.standard.string(forKey: "ueMonitorURL") ?? "http://192.168.1.100:80" }
        set { UserDefaults.standard.set(newValue, forKey: "ueMonitorURL") }
    }
    static var liveCompositePreset: String {
        get { UserDefaults.standard.string(forKey: "liveCompositePreset") ?? "UE5" }
        set { UserDefaults.standard.set(newValue, forKey: "liveCompositePreset") }
    }
}
