// swift-tools-version: 5.8
import PackageDescription
import AppleProductTypes

let package = Package(
    name: "AbuXR",
    platforms: [
        .iOS("16.0")
    ],
    products: [
        .iOSApplication(
            name: "Abu XR",
            targets: ["App"],
            bundleIdentifier: "com.saemranian.abuxr",
            teamIdentifier: "",
            displayVersion: "0.0.8.4",
            bundleVersion: "108",
            appIcon: .asset("AppIcon"),
            accentColor: .presetColor(.green),
            supportedDeviceFamilies: [
                .pad,
                .phone
            ],
            supportedInterfaceOrientations: [
                .portrait,
                .landscapeRight,
                .landscapeLeft
            ],
            capabilities: [
                .camera(purposeString: "Abu XR uses the camera and LiDAR scanner for native RealityKit ARKit experiences and Visual-Inertial-LiDAR Odometry."),
                .locationAlwaysAndWhenInUse(purposeString: "Abu XR uses background location access to log GPS coordinates during capture sessions."),
                .locationWhenInUse(purposeString: "Abu XR uses GPS to capture georeferenced camera poses outdoors."),
                .motion(purposeString: "Abu XR uses device motion sensors to record precise camera attitudes and AR tracking orientations."),
                .photoLibrary(purposeString: "Abu XR accesses your Photo Library to match and sync captured photos with 6DoF telemetry.")
            ],
            additionalInfoPlistContentFilePath: "Info.plist"
        )
    ],
    targets: [
        .executableTarget(
            name: "App",
            path: "Sources"
        )
    ]
)
