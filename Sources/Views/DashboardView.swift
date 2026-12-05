import SwiftUI
import AVFoundation
import ARKit

// Segmented device setup selector
enum CaptureMode: String, CaseIterable, Identifiable {
    case dualDevice = "DUAL-DEVICE (DSLR)"
    case singleDevice = "SINGLE-DEVICE (IN-APP)"
    var id: String { self.rawValue }
}

class CameraCoordinator: ObservableObject, CameraManagerDelegate {
    var onPhotoCaptured: ((URL, Double, String) -> Void)?
    var onCaptureError: ((Error) -> Void)?
    
    func cameraManager(_ manager: CameraManager, didCapturePhotoAt url: URL, timestamp: Double, filename: String) {
        onPhotoCaptured?(url, timestamp, filename)
    }
    
    func cameraManager(_ manager: CameraManager, didFailWithError error: Error) {
        onCaptureError?(error)
    }
}

struct DashboardView: View {
    @ObservedObject var locationManager: LocationManager
    @ObservedObject var trackingManager: MotionAndTrackingManager
    @ObservedObject private var clockBridge = AbuClockKitBridge.shared
    
    @State private var showDigitalSlate = false
    @State private var showTakesSheet = false
    
    @AppStorage("captureRate") private var captureRate: Double = 10.0
    
    @State private var sessionTimer: DispatchSourceTimer?
    @State private var sessionDuration: TimeInterval = 0.0
    @State private var entryCount = 0
    @State private var startTime: Date?
    
    // 3D Visualizer Drag Navigation State (Orbit, Pan, Zoom)
    @State private var rotX: Double = -0.4
    @State private var rotY: Double = 0.5
    @State private var panX: Double = 0.0
    @State private var panY: Double = 0.0
    @State private var panZ: Double = 0.0
    @State private var zoom: Double = 1.0
    @State private var isFollowModeActive = true // Aligns viewport to active camera coordinate by default
    
    // Hardware Load Diagnostic State
    @State private var cpuUsage: Double = 0.0
    @State private var ramUsage: Double = 0.0
    @State private var thermalStateStr: String = "NOMINAL"
    @State private var localEpochTimeStr: String = "00:00:00.000"
    @State private var hardwareTimer: Timer?
    
    // Toggles for Trajectory and Camera Position
    @State private var showTrajectory = true
    @State private var showCamera = true
    
    // Pro Camera Controls State
    @State private var captureMode: CaptureMode = .dualDevice
    @StateObject private var cameraManager = CameraManager()
    @StateObject private var cameraCoordinator = CameraCoordinator()
    
    // Preset Arrays for Shutter Speeds
    let shutterSpeeds: [Double] = [0.0, 1.0/8000.0, 1.0/4000.0, 1.0/2000.0, 1.0/1000.0, 1.0/500.0, 1.0/250.0, 1.0/125.0, 1.0/60.0, 1.0/30.0, 1.0/15.0, 1.0/8.0, 1.0/4.0, 1.0/2.0, 1.0, 2.0, 5.0, 10.0, 30.0, 60.0]
    let shutterLabels: [String] = ["AUTO", "1/8000", "1/4000", "1/2000", "1/1000", "1/500", "1/250", "1/125", "1/60", "1/30", "1/15", "1/8", "1/4", "1/2", "1.0s", "2.0s", "5.0s", "10s", "30s", "60s"]
    
    @State private var shutterSpeedIndex = 0 // Default AUTO
    @State private var isoValue: Double = 200.0 // Range: 50.0 to 3000.0
    @State private var isAutoISO = true
    @State private var wbTemperature: Double = 5000.0 // Kelvin range: 2500.0 to 9000.0
    @State private var isAutoWB = true
    @State private var isAutoFocus = true // Default auto focus
    @State private var focusPosition: Double = 1.0 // Default infinity (1.0)
    @State private var pictureFormat = "JPG" // options: JPG, HEIF, DNG
    @State private var is48MP = false // false = 12MP, true = 48MP (Quad-Pixel sensor)
    @State private var zoomFactor: Double = 1.0
    
    @State private var lastCapturedPhotoName = ""
    @State private var shutterFeedbackMessage = ""
    @State private var isCameraReady = false
    @State private var showCameraComposition = false
    @State private var showFullDiagnostics = false
    @State private var singleDeviceLayout: Int = 0 // 0 = Split, 1 = Camera Only, 2 = 3D Map Only
    @State private var activeCameraDial: String = "NONE" // NONE, FORMAT, ZOOM, SHUTTER, ISO, WB, FOCUS
    
    var body: some View {
        NavigationView {
            ZStack {
                ProTheme.background
                    .ignoresSafeArea()
                
                ScrollView(showsIndicators: false) {
                    VStack(spacing: 12) {
                        
                        // 1. Compact Swiss Track Header & Capture Mode Bar
                        VStack(spacing: 10) {
                            HStack(spacing: 8) {
                                Text("Track & Scan")
                                    .font(.system(size: 16, weight: .bold))
                                    .foregroundColor(ProTheme.textPrimary)

                                Spacer()

                                Button(action: { showDigitalSlate = true }) {
                                    HStack(spacing: 5) {
                                        Circle()
                                            .fill(clockBridge.lockState.contains("Locked") ? ProTheme.statusNominal : ProTheme.statusWarning)
                                            .frame(width: 6, height: 6)
                                        Text(clockBridge.liveSmpteTimecode)
                                            .font(.system(size: 11.5, weight: .bold, design: .monospaced))
                                            .foregroundColor(ProTheme.textPrimary)
                                    }
                                    .padding(.horizontal, 10)
                                    .padding(.vertical, 5)
                                    .background(ProTheme.cardBackground, in: Capsule())
                                    .overlay(Capsule().stroke(ProTheme.borderSubtle, lineWidth: 1))
                                }

                                Button(action: { showTakesSheet = true }) {
                                    HStack(spacing: 4) {
                                        Image(systemName: "folder")
                                            .font(.system(size: 11.5, weight: .semibold))
                                        Text("Takes")
                                            .font(.system(size: 12, weight: .semibold))
                                    }
                                    .foregroundColor(ProTheme.textPrimary)
                                    .padding(.horizontal, 10)
                                    .padding(.vertical, 5)
                                    .background(ProTheme.cardBackground, in: Capsule())
                                    .overlay(Capsule().stroke(ProTheme.borderSubtle, lineWidth: 1))
                                }

                                InfoHelpButton(topic: .loggingParams)
                            }
                            .padding(.horizontal, 16)
                            
                            Picker("Capture Setup", selection: $captureMode) {
                                Text("DSLR Rig").tag(CaptureMode.dualDevice)
                                Text("Single iPhone").tag(CaptureMode.singleDevice)
                            }
                            .pickerStyle(.segmented)
                            .padding(.horizontal, 16)
                            .disabled(trackingManager.isTrackingActive)

                            if captureMode == .singleDevice {
                                Picker("Viewport Layout", selection: $singleDeviceLayout) {
                                    Text("Split View").tag(0)
                                    Text("Camera Full").tag(1)
                                    Text("3D Map Full").tag(2)
                                }
                                .pickerStyle(.segmented)
                                .padding(.horizontal, 16)
                            }
                        }
                        .padding(.top, 8)
                        
                        // 2. Hero 3D Spatial & LiDAR Viewport (shown in Dual-Device, or Split / 3D Map Full in Single-Device)
                        if captureMode == .dualDevice || singleDeviceLayout != 1 {
                            VStack(spacing: 6) {
                                HStack(spacing: 8) {
                                    Image(systemName: "cube.transparent.fill")
                                        .font(.system(size: 12, weight: .bold))
                                        .foregroundColor(ProTheme.accentCyan)
                                    Text("3D Spatial & LiDAR Canvas")
                                        .font(.system(size: 12, weight: .bold, design: .rounded))
                                        .foregroundColor(ProTheme.textPrimary)
                                    Spacer()
                                    Text(trackingManager.isTrackingActive ? "\(trackingManager.accumulatedPointCloud.count) pts" : "Standby")
                                        .font(.system(size: 10.5, weight: .semibold, design: .monospaced))
                                        .foregroundColor(trackingManager.isTrackingActive ? ProTheme.statusNominal : ProTheme.textSecondary)
                                        .padding(.horizontal, 8)
                                        .padding(.vertical, 3)
                                        .background(ProTheme.cardBackground)
                                        .cornerRadius(6)
                                    InfoHelpButton(topic: .viewport3D)
                                }
                                .padding(.horizontal, 16)
                                
                                ZStack(alignment: .bottom) {
                                    ZStack {
                                        if showCameraComposition {
                                            ARPreviewContainer(trackingManager: trackingManager)
                                                .clipShape(RoundedRectangle(cornerRadius: 12))
                                                .opacity(0.8)
                                        }
                                        
                                        PointCloudVisualizerView(
                                            trackingManager: trackingManager,
                                            showCameraComposition: showCameraComposition,
                                            points: trackingManager.accumulatedPointCloud,
                                            isTracking: trackingManager.isTrackingActive,
                                            rotX: isFollowModeActive ? -trackingManager.pitch * Double.pi / 180.0 - Double.pi / 2.0 : rotX,
                                            rotY: isFollowModeActive ? -trackingManager.yaw * Double.pi / 180.0 : rotY,
                                            rotZ: isFollowModeActive ? -trackingManager.roll * Double.pi / 180.0 : 0.0,
                                            panX: isFollowModeActive ? trackingManager.localX : panX,
                                            panY: isFollowModeActive ? trackingManager.localY : panY,
                                            panZ: isFollowModeActive ? trackingManager.localZ : panZ,
                                            zoom: zoom,
                                            cameraPosition: (x: trackingManager.localX, y: trackingManager.localY, z: trackingManager.localZ),
                                            trajectory: trackingManager.cameraTrajectory,
                                            showTrajectory: showTrajectory,
                                            showCamera: showCamera
                                        )
                                        
                                        MultiTouchGestureOverlay(
                                            rotX: $rotX,
                                            rotY: $rotY,
                                            panX: $panX,
                                            panY: $panY,
                                            panZ: $panZ,
                                            zoom: $zoom,
                                            onInteractionBegan: {
                                                isFollowModeActive = false
                                                showCameraComposition = false
                                            }
                                        )
                                    }
                                    .frame(height: (captureMode == .singleDevice && singleDeviceLayout == 0) ? 215 : 285)
                                    .background(showCameraComposition ? Color.clear : Color(red: 0.03, green: 0.04, blue: 0.08))
                                    .cornerRadius(12)
                                    .overlay(
                                        RoundedRectangle(cornerRadius: 12)
                                            .stroke(ProTheme.borderSubtle, lineWidth: 1)
                                    )
                                    
                                    // Minimalist SF Symbol Floating Pill Bar (30pt height touch targets)
                                    ScrollView(.horizontal, showsIndicators: false) {
                                        HStack(spacing: 6) {
                                            ViewportIconButton(
                                                icon: "location.north.line.fill",
                                                label: "Follow",
                                                isActive: isFollowModeActive,
                                                activeColor: ProTheme.accentCyan
                                            ) {
                                                isFollowModeActive.toggle()
                                                if isFollowModeActive {
                                                    rotX = -trackingManager.pitch * Double.pi / 180.0 - Double.pi / 2.0
                                                    rotY = -trackingManager.yaw * Double.pi / 180.0
                                                    panX = trackingManager.localX
                                                    panY = trackingManager.localY
                                                    panZ = trackingManager.localZ
                                                    zoom = 1.0
                                                }
                                            }
                                            
                                            ViewportIconButton(
                                                icon: "scope",
                                                label: "Center",
                                                isActive: false,
                                                activeColor: ProTheme.accentCyan
                                            ) {
                                                isFollowModeActive = false
                                                rotX = -0.4
                                                rotY = -trackingManager.yaw * Double.pi / 180.0
                                                panX = trackingManager.localX
                                                panY = trackingManager.localY
                                                panZ = trackingManager.localZ
                                                zoom = 1.0
                                            }
                                            
                                            ViewportIconButton(
                                                icon: "arrow.counterclockwise",
                                                label: "Reset",
                                                isActive: false,
                                                activeColor: ProTheme.statusCritical
                                            ) {
                                                isFollowModeActive = false
                                                rotX = -0.4
                                                rotY = -0.6
                                                panX = 0.0
                                                panY = 0.0
                                                panZ = 0.0
                                                zoom = 1.0
                                            }
                                            
                                            ViewportIconButton(
                                                icon: "point.topleft.down.to.point.bottomright.curvepath",
                                                label: "Path",
                                                isActive: showTrajectory,
                                                activeColor: ProTheme.statusWarning
                                            ) {
                                                showTrajectory.toggle()
                                            }
                                            
                                            ViewportIconButton(
                                                icon: "video.fill",
                                                label: "Frustum",
                                                isActive: showCamera,
                                                activeColor: ProTheme.statusCritical
                                            ) {
                                                showCamera.toggle()
                                            }
                                            
                                            ViewportIconButton(
                                                icon: "arkit",
                                                label: "AR Comp",
                                                isActive: showCameraComposition,
                                                activeColor: ProTheme.statusNominal
                                            ) {
                                                showCameraComposition.toggle()
                                            }
                                            
                                            ViewportIconButton(
                                                icon: "viewfinder.rectangular",
                                                label: "LiDAR",
                                                isActive: trackingManager.isMappingSensorsActive,
                                                activeColor: ProTheme.accentCyan
                                            ) {
                                                trackingManager.isMappingSensorsActive.toggle()
                                            }
                                        }
                                        .padding(.horizontal, 10)
                                        .padding(.vertical, 8)
                                    }
                                }
                            }
                            .padding(.horizontal)
                        }
                        
                        // 3. Single-Device Pro Camera Viewfinder & Horizontal Dial Ribbon
                        if captureMode == .singleDevice && singleDeviceLayout != 2 {
                            singleDeviceViewfinder
                        }
                        
                        // 4. Minimal 3-Card Live Telemetry Summary Strip + Collapsible Hardware Diagnostics
                        VStack(alignment: .leading, spacing: 10) {
                            HStack(spacing: 8) {
                                createMetricPill(
                                    icon: "move.3d",
                                    title: "POSITION (m)",
                                    value: String(format: "%+.2f, %+.2f, %+.2f", trackingManager.localX, trackingManager.localY, trackingManager.localZ),
                                    color: ProTheme.accentCyan
                                )
                                createMetricPill(
                                    icon: "gyroscope",
                                    title: "ROTATION (°)",
                                    value: String(format: "%+.1f°, %+.1f°, %+.1f°", trackingManager.yaw, trackingManager.pitch, trackingManager.roll),
                                    color: .white
                                )
                                createMetricPill(
                                    icon: "waveform.path.ecg",
                                    title: "RATE & SYNC",
                                    value: String(format: "%.0f Hz • %@", trackingManager.hardwareScanHz, thermalStateStr),
                                    color: ProTheme.statusNominal
                                )
                            }
                            
                            // Collapsible Full Hardware & Clock Diagnostics Drawer
                            VStack(spacing: 0) {
                                Button(action: {
                                    withAnimation(.easeInOut(duration: 0.2)) {
                                        showFullDiagnostics.toggle()
                                    }
                                }) {
                                    HStack(spacing: 8) {
                                        Image(systemName: "cpu")
                                            .font(.system(size: 12, weight: .bold))
                                            .foregroundColor(ProTheme.accentCyan)
                                        Text("Hardware, Network & Clock Diagnostics")
                                            .font(.system(size: 11.5, weight: .bold, design: .rounded))
                                            .foregroundColor(ProTheme.textPrimary)
                                        Spacer()
                                        Text(UDPStreamingManager.getLocalIPAddress())
                                            .font(.system(size: 11, weight: .semibold, design: .monospaced))
                                            .foregroundColor(ProTheme.statusNominal)
                                        Image(systemName: showFullDiagnostics ? "chevron.up" : "chevron.down")
                                            .font(.system(size: 11, weight: .bold))
                                            .foregroundColor(ProTheme.textSecondary)
                                    }
                                    .padding(.horizontal, 12)
                                    .padding(.vertical, 10)
                                }
                                .buttonStyle(.plain)

                                if showFullDiagnostics {
                                    Divider().background(ProTheme.borderSubtle)
                                    TelemetryRow(label: "LOCAL TRACK X/Y/Z", value: String(format: "%+.3f, %+.3f, %+.3f m", trackingManager.localX, trackingManager.localY, trackingManager.localZ), highlight: .cyan)
                                    Divider().background(Color.gray.opacity(0.1))
                                    TelemetryRow(label: "DEVICE YAW/PITCH/ROLL", value: String(format: "%+.1f°, %+.1f°, %+.1f°", trackingManager.yaw, trackingManager.pitch, trackingManager.roll), highlight: .white)
                                    Divider().background(Color.gray.opacity(0.1))
                                    TelemetryRow(label: "BARO HEIGHT/PRESSURE", value: trackingManager.barometerActive ? String(format: "%+.3fm  (%.3f kPa)", trackingManager.relativeAltitude, trackingManager.pressureInKPa) : "NO BAROMETER ACCORD", highlight: .purple)
                                    Divider().background(Color.gray.opacity(0.1))
                                    TelemetryRow(label: "GNSS ABSOLUTE COORDS", value: locationManager.isGPSEnabled ? String(format: "%.6f, %.6f (±%.1fm)", locationManager.latitude, locationManager.longitude, locationManager.horizontalAccuracy) : "INDOOR GEODETIC FALLBACK", highlight: locationManager.isGPSEnabled ? .green : .orange)
                                    Divider().background(Color.gray.opacity(0.1))
                                    TelemetryRow(label: "SYS HARDWARE LOAD (CPU/RAM)", value: String(format: "CPU: %.1f%%  RAM: %.1f%%", cpuUsage, ramUsage), highlight: cpuUsage > 80.0 || ramUsage > 80.0 ? .red : .green)
                                    Divider().background(Color.gray.opacity(0.1))
                                    TelemetryRow(label: "IPHONE THERMAL STATE (TEMP)", value: thermalStateStr, highlight: thermalStateStr == "NOMINAL" ? .green : (thermalStateStr == "FAIR" ? .yellow : .red))
                                    Divider().background(Color.gray.opacity(0.1))
                                    TelemetryRow(label: "MOBILE EPOCH SYSTEM TIME", value: localEpochTimeStr, highlight: .orange)
                                    Divider().background(Color.gray.opacity(0.1))
                                    TelemetryRow(label: "ABU CLOCK SMPTE TIMECODE", value: "\(AbuClockKitBridge.shared.liveSmpteTimecode)  [\(AbuClockKitBridge.shared.liveBcdHex)]", highlight: .cyan)
                                    Divider().background(Color.gray.opacity(0.1))
                                    TelemetryRow(label: "ABU CLOCK KALMAN PLL", value: String(format: "%@ (%+.1f ppb)", AbuClockKitBridge.shared.lockState, AbuClockKitBridge.shared.driftPpb), highlight: .green)
                                    Divider().background(Color.gray.opacity(0.1))
                                    TelemetryRow(label: "MOBILE LOCAL IP ADDRESS", value: UDPStreamingManager.getLocalIPAddress(), highlight: .green)
                                    Divider().background(Color.gray.opacity(0.1))
                                    TelemetryRow(label: "HARDWARE SCAN HZ (LOCKED)", value: String(format: "%.1f Hz", trackingManager.hardwareScanHz), highlight: .cyan)
                                    Divider().background(Color.gray.opacity(0.1))
                                    TelemetryRow(label: "SESSION TELEMETRY DATA", value: trackingManager.activeSessionID != nil ? "ID: \(String(trackingManager.activeSessionID!.suffix(8)))  [REC: \(trackingManager.entryCount)]" : "STREAM DISCONNECTED", highlight: .yellow)
                                }
                            }
                            .background(ProTheme.cardBackground)
                            .cornerRadius(12)
                            .overlay(RoundedRectangle(cornerRadius: 12).stroke(ProTheme.borderSubtle, lineWidth: 1))
                        }
                        .padding(.horizontal)
                        .padding(.bottom, 16)
                    }
                }
                .safeAreaInset(edge: .bottom) {
                    // Fixed Bottom Primary Action Bar (Always reachable without scrolling — IOS-UX-02)
                    HStack(spacing: 10) {
                        Button(action: {
                            if trackingManager.isTrackingActive {
                                stopSession()
                            } else {
                                startSession()
                            }
                        }) {
                            HStack(spacing: 10) {
                                Image(systemName: trackingManager.isTrackingActive ? "stop.circle.fill" : "record.circle")
                                    .font(.system(size: 18, weight: .bold))
                                    .foregroundColor(trackingManager.isTrackingActive ? ProTheme.statusCritical : ProTheme.accentCyan)
                                
                                Text(trackingManager.isTrackingActive ? "STOP CAPTURE" : "START CAPTURE")
                                    .font(.system(size: 13, weight: .black, design: .rounded))
                                    .foregroundColor(.white)
                                
                                Spacer()
                                
                                Text(trackingManager.isTrackingActive ? formatDuration(trackingManager.sessionDuration) : "READY")
                                    .font(.system(size: 11, weight: .bold, design: .monospaced))
                                    .foregroundColor(trackingManager.isTrackingActive ? ProTheme.statusCritical : ProTheme.textSecondary)
                                    .padding(.horizontal, 8)
                                    .padding(.vertical, 4)
                                    .background(Color.black.opacity(0.35))
                                    .cornerRadius(6)
                            }
                            .padding(.horizontal, 14)
                            .frame(height: 50)
                            .background(ProTheme.cardBackground)
                            .cornerRadius(12)
                            .overlay(RoundedRectangle(cornerRadius: 12).stroke(trackingManager.isTrackingActive ? ProTheme.statusCritical.opacity(0.6) : ProTheme.accentCyan.opacity(0.45), lineWidth: 1.2))
                        }

                        if captureMode == .singleDevice {
                            Button(action: {
                                triggerInAppCapture()
                            }) {
                                VStack(spacing: 2) {
                                    Image(systemName: "camera.shutter.button.fill")
                                        .font(.system(size: 16, weight: .bold))
                                    Text("SNAP")
                                        .font(.system(size: 10.5, weight: .black, design: .rounded))
                                }
                                .foregroundColor(.white)
                                .frame(width: 58, height: 50)
                                .background(ProTheme.statusCritical.opacity(0.85))
                                .cornerRadius(12)
                                .overlay(RoundedRectangle(cornerRadius: 12).stroke(Color.white.opacity(0.4), lineWidth: 1))
                            }
                        }
                        
                        Button(action: {
                            RigSettings.isGPSEnabled.toggle()
                            locationManager.isGPSEnabled = RigSettings.isGPSEnabled
                        }) {
                            VStack(spacing: 2) {
                                Image(systemName: locationManager.isGPSEnabled ? "location.fill" : "location.slash")
                                    .font(.system(size: 14, weight: .bold))
                                Text("GPS")
                                    .font(.system(size: 10.5, weight: .bold, design: .rounded))
                            }
                            .foregroundColor(locationManager.isGPSEnabled ? ProTheme.statusNominal : ProTheme.statusWarning)
                            .frame(width: 52, height: 50)
                            .background(ProTheme.cardBackground)
                            .cornerRadius(12)
                            .overlay(RoundedRectangle(cornerRadius: 12).stroke(locationManager.isGPSEnabled ? ProTheme.statusNominal.opacity(0.35) : ProTheme.statusWarning.opacity(0.35), lineWidth: 1))
                        }
                    }
            .padding(.horizontal, 16)
            .padding(.vertical, 8)
            .background(ProTheme.surface.opacity(0.96))
        }
        }
        .navigationBarHidden(true)
        .fullScreenCover(isPresented: $showDigitalSlate) {
            AbuClockSlateView()
        }
        .sheet(isPresented: $showTakesSheet) {
            SessionsView(showDismissButton: true)
        }
        }
        .onAppear {
            locationManager.isGPSEnabled = RigSettings.isGPSEnabled
            
            // Wire up camera driver delegate callbacks
            cameraManager.delegate = cameraCoordinator
            cameraCoordinator.onPhotoCaptured = { url, timestamp, filename in
                self.handleInAppPhotoCaptured(url: url, timestamp: timestamp, filename: filename)
            }
            cameraCoordinator.onCaptureError = { error in
                DispatchQueue.main.async {
                    self.shutterFeedbackMessage = "CAPTURE FAILED"
                    if self.trackingManager.isTrackingActive {
                        self.trackingManager.resumeARKitSession()
                    }
                }
            }
            
            // Prevent tab-switching conflicts by keeping camera session active during scan
            if trackingManager.activeSessionID == nil {
                cameraManager.setupCamera { success in
                    DispatchQueue.main.async {
                        self.isCameraReady = success
                        print("CameraManager Setup: \(success)")
                    }
                }
            }
            
            // Periodic Hardware Diagnostics & System Clock Timer (50ms refresh for smooth millisecond clock)
            var ticks = 0
            hardwareTimer = Timer.scheduledTimer(withTimeInterval: 0.05, repeats: true) { _ in
                self.localEpochTimeStr = getEpochClockString()
                ticks += 1
                if ticks % 20 == 0 { // every 1.0s, update CPU/RAM metrics
                    self.cpuUsage = getCPUUsage()
                    self.ramUsage = getMemoryUsage().used
                    self.thermalStateStr = getThermalStateString()
                }
            }
        }
        .onDisappear {
            hardwareTimer?.invalidate()
            hardwareTimer = nil
            if trackingManager.activeSessionID == nil {
                cameraManager.stopHardwareSession()
            }
        }
        .onChange(of: captureRate) { newRate in
            if trackingManager.activeSessionID != nil {
                trackingManager.rescheduleSessionTimer(newRate: newRate)
            }
        }
    }
    
    // MARK: - Session Controllers
    
    private func startSession() {
        // Prevent screen auto-lock to keep tracking active
        UIApplication.shared.isIdleTimerDisabled = true
        
        // Start physical managers
        locationManager.startUpdates()
        trackingManager.startTracking(frequency: captureRate)
        
        // Automatically snap viewport to active camera coordinate
        self.panX = trackingManager.localX
        self.panY = trackingManager.localY
        self.panZ = trackingManager.localZ
        self.rotY = -trackingManager.yaw * Double.pi / 180.0
        
        // Trigger shared, persistent high-precision session capture
        trackingManager.startSessionTimer(captureRate: captureRate)
        
        // Start in-app camera session if active
        if captureMode == .singleDevice, let sessionID = trackingManager.activeSessionID {
            cameraManager.startSession(sessionID: sessionID)
        }
    }
    
    private func stopSession() {
        // Restore standard screen auto-lock behavior
        UIApplication.shared.isIdleTimerDisabled = false
        
        // Stop in-app camera session
        if captureMode == .singleDevice {
            cameraManager.stopSession()
        }
        
        // Write details to history index in UserDefaults
        if let sessionID = trackingManager.activeSessionID, let start = trackingManager.startTime {
            let sessionInfo: [String: Any] = [
                "id": sessionID,
                "startTime": start.timeIntervalSince1970,
                "endTime": Date().timeIntervalSince1970,
                "entryCount": trackingManager.entryCount,
                "isGPSEnabled": locationManager.isGPSEnabled
            ]
            
            var history = UserDefaults.standard.array(forKey: "sessionHistory") as? [[String: Any]] ?? []
            history.insert(sessionInfo, at: 0)
            UserDefaults.standard.set(history, forKey: "sessionHistory")
        }
        
        // Stop persistent session capturing timer and hardware tracking
        trackingManager.stopSessionTimer()
        trackingManager.stopTracking()
        locationManager.stopUpdates()
        TelemetryLogger.shared.stopSession(sparsePointCloud: trackingManager.accumulatedPointCloud)
    }
    
    // Live microsecond-accurate photo georeferencer for Single-Device In-App RAW captures
    private func handleInAppPhotoCaptured(url: URL, timestamp: Double, filename: String) {
        let lx = Double(RigSettings.leverArmX) / 100.0
        let ly = Double(RigSettings.leverArmY) / 100.0
        let lz = Double(RigSettings.leverArmZ) / 100.0
        
        let qw = trackingManager.q_w
        let qx = trackingManager.q_x
        let qy = trackingManager.q_y
        let qz = trackingManager.q_z
        
        // 3D vector rotation by unit quaternion
        let num1 = qx * 2.0
        let num2 = qy * 2.0
        let num3 = qz * 2.0
        let num4 = qx * num1
        let num5 = qy * num2
        let num6 = qz * num3
        let num7 = qx * num2
        let num8 = qx * num3
        let num9 = qy * num3
        let num10 = qw * num1
        let num11 = qw * num2
        let num12 = qw * num3
        
        let rx = (1.0 - (num5 + num6)) * lx + (num7 - num12) * ly + (num8 + num11) * lz
        let ry = (num7 + num12) * lx + (1.0 - (num4 + num6)) * ly + (num9 - num10) * lz
        let rz = (num8 - num11) * lx + (num9 + num10) * ly + (1.0 - (num4 + num5)) * lz
        
        let correctedX = trackingManager.localX
        let correctedY = trackingManager.localY
        let correctedZ = trackingManager.localZ
        
        var correctedLat = locationManager.latitude
        var correctedLon = locationManager.longitude
        let correctedGpsAlt = locationManager.altitude - rz
        
        if locationManager.isGPSEnabled && locationManager.latitude != 0.0 {
            let latOffsetDeg = ry / 111111.0
            let lonOffsetDeg = rx / (111111.0 * cos(locationManager.latitude * .pi / 180.0))
            correctedLat -= latOffsetDeg
            correctedLon -= lonOffsetDeg
        }
        
        let row = String(
            format: "%@,%.6f,%.6f,%.6f,%.6f,%.8f,%.8f,%.6f,%.4f,%.4f,%.4f,%.3f\n",
            filename,
            correctedX,
            correctedY,
            correctedZ,
            trackingManager.relativeAltitude - rz,
            correctedLat,
            correctedLon,
            correctedGpsAlt,
            trackingManager.yaw,
            trackingManager.pitch,
            trackingManager.roll,
            0.0 // time difference is 0.0s since it's perfectly synchronized on-device!
        )
        
        if let sessionID = trackingManager.activeSessionID {
            let fileManager = FileManager.default
            guard let documentsURL = fileManager.urls(for: .documentDirectory, in: .userDomainMask).first else { return }
            let sessionFolderURL = documentsURL.appendingPathComponent("Sessions").appendingPathComponent(sessionID)
            let metashapeCSVURL = sessionFolderURL.appendingPathComponent("metashape_cameras.csv")
            
            if !fileManager.fileExists(atPath: metashapeCSVURL.path) {
                let header = "label,x_local_m,y_local_m,z_local_m,baro_alt_m,latitude,longitude,gps_alt_m,yaw,pitch,roll,time_diff_sec\n"
                try? (header + row).write(to: metashapeCSVURL, atomically: true, encoding: .utf8)
            } else {
                if let fileHandle = try? FileHandle(forWritingTo: metashapeCSVURL) {
                    fileHandle.seekToEndOfFile()
                    if let data = row.data(using: .utf8) {
                        fileHandle.write(data)
                    }
                    fileHandle.closeFile()
                }
            }
            
            // Record synchronized Photo + LiDAR Depth Snapshot into .abuscan.json and COLMAP images.txt
            let stamp = cameraManager.lastOpticalStamp ?? AbuClockKitBridge.shared.stampMonotonicNanoseconds(AbuClockKitBridge.currentMachNanoseconds())
            TelemetryLogger.shared.recordSynchronizedCapture(
                stamp: stamp,
                photoFilename: filename,
                lidarSnapshotPoints: trackingManager.sparsePointCloud,
                qw: qw, qx: qx, qy: qy, qz: qz,
                tx: correctedX, ty: correctedY, tz: correctedZ
            )
        }
        
        // Set tactile shutter HUD confirmation and increment session record count
        DispatchQueue.main.async {
            self.entryCount += 1
            self.shutterFeedbackMessage = "SAVED: \(filename)"
            DispatchQueue.main.asyncAfter(deadline: .now() + 1.5) {
                if self.shutterFeedbackMessage == "SAVED: \(filename)" {
                    self.shutterFeedbackMessage = ""
                }
            }
        }
    }
    
    private func updateManualExposure() {
        let selectedShutter = shutterSpeeds[shutterSpeedIndex]
        
        // Auto-toggle ISO to manual if manual shutter speed is chosen (iOS requirement)
        if selectedShutter != 0.0 && isAutoISO {
            // Run on next runloop cycle to prevent layout engine warning
            DispatchQueue.main.async {
                self.isAutoISO = false
            }
        }
        
        let targetISO = isAutoISO ? 0.0 : isoValue
        let targetWB = isAutoWB ? 0.0 : wbTemperature
        cameraManager.updateExposureAndWB(shutterSpeed: selectedShutter, iso: targetISO, wbTemperature: targetWB)
    }
    
    private func updateManualFocus() {
        cameraManager.updateFocus(isAutoFocus: isAutoFocus, lensPosition: focusPosition)
    }
     private func triggerInAppCapture() {
        if trackingManager.isTrackingActive {
            shutterFeedbackMessage = "CAPTURING..."
            
            // Asynchronously capture high-resolution frame concurrently from the active ARSession (zero tracking pause!)
            trackingManager.arSession.captureHighResolutionFrame { (highResFrame, error) in
                if let error = error {
                    print("DashboardView: Failed to capture high-res frame: \(error.localizedDescription)")
                    DispatchQueue.main.async {
                        self.shutterFeedbackMessage = "CAPTURE FAILED"
                    }
                    return
                }
                
                guard let frame = highResFrame else {
                    DispatchQueue.main.async {
                        self.shutterFeedbackMessage = "NO FRAME"
                    }
                    return
                }
                
                let pixelBuffer = frame.capturedImage
                let ext = self.pictureFormat == "HEIF" ? "HEIC" : "JPG"
                let expHalfSec = (frame.camera.exposureDuration > 0 ? frame.camera.exposureDuration : 0.008) * 0.5
                let stamp = AbuClockKitBridge.shared.stampArKitTimestamp(
                    arFrameTimestampSeconds: frame.timestamp + expHalfSec,
                    fileExtension: ext.lowercased()
                )
                let timestamp = max((Double(stamp.disciplinedTaiNanoseconds) * 1.0e-9) - AbuClockKitBridge.taiMinusUtcSeconds, Date().timeIntervalSince1970)
                
                guard let sessionID = self.trackingManager.activeSessionID else { return }
                let fileManager = FileManager.default
                guard let documentsURL = fileManager.urls(for: .documentDirectory, in: .userDomainMask).first else { return }
                let sessionFolderURL = documentsURL.appendingPathComponent("Sessions").appendingPathComponent(sessionID)
                
                let token = stamp.smpteTimecode.replacingOccurrences(of: ":", with: "").replacingOccurrences(of: ";", with: "")
                let filename = "\(stamp.sensorId)_\(token)_\(stamp.disciplinedTaiNanoseconds)_IMG_\(self.entryCount + 1255).\(ext)"
                let fileURL = sessionFolderURL.appendingPathComponent(filename)
                
                DispatchQueue.global(qos: .userInitiated).async {
                    let ciImage = CIImage(cvPixelBuffer: pixelBuffer)
                    let context = CIContext()
                    var success = false
                    
                    if self.pictureFormat == "HEIF", #available(iOS 11.0, *) {
                        if let heifData = context.heifRepresentation(of: ciImage, format: .RGBA8, colorSpace: CGColorSpaceCreateDeviceRGB(), options: [:]) {
                            do {
                                try heifData.write(to: fileURL)
                                success = true
                            } catch {
                                print("DashboardView: Failed to write HEIF: \(error)")
                                success = false
                            }
                        }
                    } else {
                        if let jpegData = context.jpegRepresentation(of: ciImage, colorSpace: CGColorSpaceCreateDeviceRGB(), options: [:]) {
                            do {
                                try jpegData.write(to: fileURL)
                                success = true
                            } catch {
                                print("DashboardView: Failed to write JPEG: \(error)")
                                success = false
                            }
                        }
                    }
                    
                    DispatchQueue.main.async {
                        if success {
                            print("DashboardView: Instantly saved high-resolution georeferenced AR photo: \(fileURL.path)")
                            self.shutterFeedbackMessage = "SAVED"
                            self.handleInAppPhotoCaptured(url: fileURL, timestamp: timestamp * 1000.0, filename: filename)
                        } else {
                            self.shutterFeedbackMessage = "WRITE ERROR"
                        }
                    }
                }
            }
        } else {
            // Standard non-georeferenced viewport aim capture
            cameraManager.capturePhoto(format: pictureFormat, is48MP: is48MP)
        }
    }
    
    private func getEpochClockString() -> String {
        let now = Date()
        let formatter = DateFormatter()
        formatter.dateFormat = "HH:mm:ss"
        let timeStr = formatter.string(from: now)
        let ms = Int((now.timeIntervalSince1970.truncatingRemainder(dividingBy: 1)) * 1000)
        return String(format: "%@.%03d  (%.3f)", timeStr, ms, now.timeIntervalSince1970)
    }
    
    private func formatDuration(_ interval: TimeInterval) -> String {
        let minutes = Int(interval) / 60
        let seconds = Int(interval) % 60
        let tenths = Int((interval.truncatingRemainder(dividingBy: 1)) * 10)
        return String(format: "%02d:%02d.%d", minutes, seconds, tenths)
    }
    
    private func getThermalStateString() -> String {
        switch ProcessInfo.processInfo.thermalState {
        case .nominal: return "NOMINAL"
        case .fair: return "FAIR"
        case .serious: return "SERIOUS"
        case .critical: return "CRITICAL"
        @unknown default: return "UNKNOWN"
        }
    }
    
    private func getCPUUsage() -> Double {
        var threadList: thread_act_array_t?
        var threadCount: mach_msg_type_number_t = 0
        
        let result = withUnsafeMutablePointer(to: &threadList) {
            $0.withMemoryRebound(to: thread_act_array_t?.self, capacity: 1) {
                task_threads(mach_task_self_, $0, &threadCount)
            }
        }
        
        if result != KERN_SUCCESS { return 0.0 }
        
        var totalCPU: Double = 0.0
        if let threadList = threadList {
            for i in 0..<Int(threadCount) {
                var threadInfo = thread_basic_info()
                var threadInfoCount = mach_msg_type_number_t(THREAD_INFO_MAX)
                
                let infoResult = withUnsafeMutablePointer(to: &threadInfo) {
                    $0.withMemoryRebound(to: integer_t.self, capacity: 1) {
                        thread_info(threadList[i], thread_flavor_t(THREAD_BASIC_INFO), $0, &threadInfoCount)
                    }
                }
                
                if infoResult == KERN_SUCCESS {
                    if (threadInfo.flags & TH_FLAGS_IDLE) == 0 {
                        totalCPU += Double(threadInfo.cpu_usage) / Double(TH_USAGE_SCALE) * 100.0
                    }
                }
            }
            
            let size = MemoryLayout<thread_t>.size * Int(threadCount)
            vm_deallocate(mach_task_self_, vm_address_t(bitPattern: threadList), vm_size_t(size))
        }
        
        return min(totalCPU, 100.0)
    }

    private func getMemoryUsage() -> (used: Double, total: Double) {
        var stats = mach_task_basic_info()
        var count = mach_msg_type_number_t(MemoryLayout<mach_task_basic_info>.size / 4)
        
        let kerr = withUnsafeMutablePointer(to: &stats) {
            $0.withMemoryRebound(to: integer_t.self, capacity: 1) {
                task_info(mach_task_self_, task_flavor_t(MACH_TASK_BASIC_INFO), $0, &count)
            }
        }
        
        if kerr == KERN_SUCCESS {
            let usedBytes = Double(stats.resident_size)
            let totalBytes = Double(ProcessInfo.processInfo.physicalMemory)
            
            let totalGB = totalBytes / 1024.0 / 1024.0 / 1024.0
            
            let pct = (usedBytes / totalBytes) * 100.0
            return (used: pct, total: totalGB)
        }
        
        return (used: 0.0, total: 0.0)
    }
    
    private func createMetricPill(icon: String, title: String, value: String, color: Color) -> some View {
        VStack(alignment: .leading, spacing: 4) {
            HStack(spacing: 4) {
                Image(systemName: icon)
                    .font(.system(size: 10.5, weight: .bold))
                    .foregroundColor(color)
                Text(title)
                    .font(.system(size: 10.5, weight: .bold, design: .rounded))
                    .foregroundColor(ProTheme.textSecondary)
            }
            Text(value)
                .font(.system(size: 11, weight: .black, design: .monospaced))
                .foregroundColor(color)
                .lineLimit(1)
                .minimumScaleFactor(0.75)
        }
        .padding(.horizontal, 10)
        .padding(.vertical, 8)
        .frame(maxWidth: .infinity, alignment: .leading)
        .background(ProTheme.cardBackground)
        .cornerRadius(10)
        .overlay(RoundedRectangle(cornerRadius: 10).stroke(ProTheme.borderSubtle, lineWidth: 1))
    }

    private func cameraDialPill(id: String, icon: String, label: String, value: String, accent: Color = ProTheme.accentCyan) -> some View {
        let isSelected = (activeCameraDial == id)
        return Button(action: {
            UIImpactFeedbackGenerator(style: .light).impactOccurred()
            withAnimation(.easeInOut(duration: 0.18)) {
                activeCameraDial = isSelected ? "NONE" : id
            }
        }) {
            VStack(alignment: .leading, spacing: 2) {
                HStack(spacing: 4) {
                    Image(systemName: icon)
                        .font(.system(size: 10.5, weight: .bold))
                    Text(label)
                        .font(.system(size: 10.5, weight: .bold, design: .rounded))
                }
                .foregroundColor(isSelected ? accent : ProTheme.textSecondary)

                Text(value)
                    .font(.system(size: 11, weight: .black, design: .monospaced))
                    .foregroundColor(isSelected ? accent : .white)
            }
            .padding(.horizontal, 10)
            .padding(.vertical, 6)
            .background(isSelected ? accent.opacity(0.18) : ProTheme.surfaceElevated)
            .cornerRadius(8)
            .overlay(
                RoundedRectangle(cornerRadius: 8)
                    .stroke(isSelected ? accent.opacity(0.8) : ProTheme.borderSubtle, lineWidth: 1)
            )
        }
        .buttonStyle(.plain)
    }

    private var singleDeviceViewfinder: some View {
        let activeFormatLabel: String = {
            if trackingManager.isTrackingActive {
                let arFmt = (pictureFormat == "HEIF") ? "HEIC" : "JPG"
                return "AR \(arFmt)"
            } else {
                return "\(pictureFormat)\(is48MP ? " 48M" : "")"
            }
        }()

        return VStack(spacing: 8) {
            HStack(spacing: 8) {
                Image(systemName: "camera.aperture")
                    .font(.system(size: 12, weight: .bold))
                    .foregroundColor(ProTheme.statusCritical)
                Text("Optical Viewfinder & Pro Shutter")
                    .font(.system(size: 12, weight: .bold, design: .rounded))
                    .foregroundColor(ProTheme.textPrimary)
                Spacer()
                if !shutterFeedbackMessage.isEmpty {
                    Text(shutterFeedbackMessage)
                        .font(.system(size: 10.5, weight: .black, design: .monospaced))
                        .foregroundColor(ProTheme.statusNominal)
                        .padding(.horizontal, 6)
                        .padding(.vertical, 2)
                        .background(ProTheme.statusNominal.opacity(0.15))
                        .cornerRadius(4)
                }
                InfoHelpButton(topic: .proCameraHud)
            }
            .padding(.horizontal, 16)
            
            ZStack(alignment: .bottom) {
                if isCameraReady || trackingManager.isTrackingActive {
                    ZStack {
                        if trackingManager.isTrackingActive {
                            ARPreviewContainer(trackingManager: trackingManager)
                        } else {
                            CameraPreviewContainer(previewLayer: cameraManager.getPreviewLayer())
                        }
                        
                        // Compact Session Save Badge Overlay
                        VStack {
                            HStack {
                                HStack(spacing: 4) {
                                    Image(systemName: "folder.fill")
                                        .font(.system(size: 10.5))
                                    Text("Sessions/\(trackingManager.activeSessionID?.suffix(8) ?? "OPTICAL STANDBY")")
                                        .font(.system(size: 10.5, weight: .bold, design: .monospaced))
                                }
                                .foregroundColor(ProTheme.accentCyan)
                                .padding(.horizontal, 7)
                                .padding(.vertical, 4)
                                .background(Color.black.opacity(0.65))
                                .cornerRadius(6)
                                Spacer()
                                Text(trackingManager.isTrackingActive ? "HI-RES AR + 6DoF EXIF" : "OPTICAL PRO (DNG/48MP)")
                                    .font(.system(size: 10.5, weight: .black, design: .monospaced))
                                    .foregroundColor(trackingManager.isTrackingActive ? ProTheme.statusNominal : ProTheme.accentCyan)
                                    .padding(.horizontal, 7)
                                    .padding(.vertical, 4)
                                    .background(Color.black.opacity(0.65))
                                    .cornerRadius(6)
                            }
                            Spacer()
                        }
                        .padding(8)
                        .allowsHitTesting(false)
                    }
                    .frame(maxWidth: .infinity)
                    .frame(height: singleDeviceLayout == 1 ? 290 : 210)
                    .cornerRadius(12)
                    .overlay(RoundedRectangle(cornerRadius: 12).stroke(ProTheme.borderSubtle, lineWidth: 1))
                } else {
                    VStack(spacing: 10) {
                        Image(systemName: "camera.fill")
                            .font(.title2)
                            .foregroundColor(ProTheme.textSecondary)
                        Text("Initializing optical sensor...")
                            .font(.system(size: 11, weight: .semibold, design: .rounded))
                            .foregroundColor(ProTheme.textSecondary)
                    }
                    .frame(maxWidth: .infinity)
                    .frame(height: 210)
                    .background(ProTheme.cardBackground)
                    .cornerRadius(12)
                }
                
                // Tactile Circular DSLR Shutter Button overlay (Always enabled: AR Hi-Res during tracking, Optical DNG/48MP when standby — IOS-UX-01)
                Button(action: {
                    triggerInAppCapture()
                }) {
                    ZStack {
                        Circle()
                            .fill(Color.white.opacity(0.18))
                            .frame(width: 56, height: 56)
                        Circle()
                            .stroke(Color.white, lineWidth: 2.5)
                            .frame(width: 50, height: 50)
                        Circle()
                            .fill(trackingManager.isTrackingActive ? ProTheme.statusCritical : ProTheme.accentCyan)
                            .frame(width: 40, height: 40)
                    }
                }
                .padding(.bottom, 10)
            }
            .padding(.horizontal)
            
            // Blackmagic-Style Horizontal Pro Camera Dial Ribbon (Tap any pill to expand its precision control)
            VStack(alignment: .leading, spacing: 8) {
                ScrollView(.horizontal, showsIndicators: false) {
                    HStack(spacing: 8) {
                        cameraDialPill(
                            id: "FORMAT",
                            icon: "doc.richtext",
                            label: "FORMAT",
                            value: activeFormatLabel,
                            accent: ProTheme.statusCritical
                        )
                        cameraDialPill(
                            id: "ZOOM",
                            icon: "plus.magnifyingglass",
                            label: "LENS",
                            value: String(format: "%.1fx", zoomFactor),
                            accent: ProTheme.accentCyan
                        )
                        cameraDialPill(
                            id: "SHUTTER",
                            icon: "timer",
                            label: "SHUTTER",
                            value: shutterLabels[shutterSpeedIndex],
                            accent: ProTheme.accentCyan
                        )
                        cameraDialPill(
                            id: "ISO",
                            icon: "camera.metering.matrix",
                            label: "ISO",
                            value: isAutoISO ? "AUTO" : String(format: "%.0f", isoValue),
                            accent: ProTheme.accentCyan
                        )
                        cameraDialPill(
                            id: "WB",
                            icon: "sun.max.fill",
                            label: "WB",
                            value: isAutoWB ? "AUTO" : String(format: "%.0fK", wbTemperature),
                            accent: ProTheme.statusWarning
                        )
                        cameraDialPill(
                            id: "FOCUS",
                            icon: "viewfinder",
                            label: "FOCUS",
                            value: isAutoFocus ? "AF" : (focusPosition == 1.0 ? "INF" : String(format: "%.2f", focusPosition)),
                            accent: ProTheme.statusNominal
                        )
                    }
                    .padding(.horizontal, 2)
                }

                // Active Parameter Precision Drawer (Only visible when a pill is tapped)
                if activeCameraDial != "NONE" {
                    VStack(spacing: 10) {
                        if activeCameraDial == "FORMAT" {
                            VStack(alignment: .leading, spacing: 8) {
                                HStack {
                                    Picker("Format", selection: $pictureFormat) {
                                        Text("JPG").tag("JPG")
                                        Text("HEIF").tag("HEIF")
                                        Text("RAW (DNG)").tag("DNG")
                                    }
                                    .pickerStyle(.segmented)
                                    Spacer(minLength: 12)
                                    Toggle("48MP", isOn: $is48MP)
                                        .font(.system(size: 11, weight: .bold, design: .rounded))
                                        .toggleStyle(SwitchToggleStyle(tint: ProTheme.statusCritical))
                                        .fixedSize()
                                }
                                if trackingManager.isTrackingActive && (pictureFormat == "DNG" || is48MP) {
                                    Text("ℹ Active ARKit 6DoF capture records zero-interruption Hi-Res \(pictureFormat == "HEIF" ? "HEIC" : "JPG") + LiDAR poses. Stop AR tracking to shoot standalone RAW (DNG) / 48MP stills.")
                                        .font(.system(size: 10.5, weight: .semibold, design: .rounded))
                                        .foregroundColor(ProTheme.statusWarning)
                                }
                            }
                        } else if activeCameraDial == "ZOOM" {
                            VStack(spacing: 8) {
                                HStack(spacing: 6) {
                                    ForEach([0.5, 1.0, 2.0, 5.0, 10.0, 25.0], id: \.self) { factor in
                                        Button(action: {
                                            zoomFactor = factor
                                            cameraManager.setZoomFactor(zoomFactor)
                                        }) {
                                            Text(String(format: "%.1fx", factor))
                                                .font(.system(size: 10.5, weight: .bold, design: .monospaced))
                                                .foregroundColor(zoomFactor == factor ? ProTheme.accentCyan : .white)
                                                .padding(.horizontal, 8)
                                                .padding(.vertical, 5)
                                                .background(zoomFactor == factor ? ProTheme.accentCyan.opacity(0.2) : Color.white.opacity(0.06))
                                                .cornerRadius(6)
                                        }
                                    }
                                }
                                Slider(value: $zoomFactor, in: 0.5...25.0, step: 0.1)
                                    .tint(ProTheme.accentCyan)
                                    .onChange(of: zoomFactor) { newValue in
                                        cameraManager.setZoomFactor(newValue)
                                    }
                            }
                        } else if activeCameraDial == "SHUTTER" {
                            ScrollView(.horizontal, showsIndicators: false) {
                                HStack(spacing: 6) {
                                    ForEach(0..<shutterLabels.count, id: \.self) { idx in
                                        Button(action: {
                                            shutterSpeedIndex = idx
                                            updateManualExposure()
                                        }) {
                                            Text(shutterLabels[idx])
                                                .font(.system(size: 10.5, weight: .bold, design: .monospaced))
                                                .foregroundColor(shutterSpeedIndex == idx ? .black : .white)
                                                .padding(.horizontal, 9)
                                                .padding(.vertical, 6)
                                                .background(shutterSpeedIndex == idx ? ProTheme.accentCyan : Color.white.opacity(0.08))
                                                .cornerRadius(6)
                                        }
                                    }
                                }
                            }
                        } else if activeCameraDial == "ISO" {
                            VStack(spacing: 6) {
                                HStack {
                                    Text("ISO Sensitivity")
                                        .font(.system(size: 11, weight: .semibold))
                                        .foregroundColor(ProTheme.textSecondary)
                                    Spacer()
                                    Toggle("Auto ISO", isOn: $isAutoISO)
                                        .font(.system(size: 10.5, weight: .bold))
                                        .toggleStyle(SwitchToggleStyle(tint: ProTheme.accentCyan))
                                        .fixedSize()
                                        .onChange(of: isAutoISO) { _ in updateManualExposure() }
                                }
                                if !isAutoISO {
                                    Slider(value: $isoValue, in: 50...3000, step: 50)
                                        .tint(ProTheme.accentCyan)
                                        .onChange(of: isoValue) { _ in updateManualExposure() }
                                }
                            }
                        } else if activeCameraDial == "WB" {
                            VStack(spacing: 6) {
                                HStack {
                                    Text("Color Temperature (Kelvin)")
                                        .font(.system(size: 11, weight: .semibold))
                                        .foregroundColor(ProTheme.textSecondary)
                                    Spacer()
                                    Toggle("Auto WB", isOn: $isAutoWB)
                                        .font(.system(size: 10.5, weight: .bold))
                                        .toggleStyle(SwitchToggleStyle(tint: ProTheme.statusWarning))
                                        .fixedSize()
                                        .onChange(of: isAutoWB) { _ in updateManualExposure() }
                                }
                                if !isAutoWB {
                                    Slider(value: $wbTemperature, in: 2500...9000, step: 100)
                                        .tint(ProTheme.statusWarning)
                                        .onChange(of: wbTemperature) { _ in updateManualExposure() }
                                }
                            }
                        } else if activeCameraDial == "FOCUS" {
                            VStack(spacing: 6) {
                                HStack {
                                    Text("Lens Focus Distance")
                                        .font(.system(size: 11, weight: .semibold))
                                        .foregroundColor(ProTheme.textSecondary)
                                    Spacer()
                                    Toggle("Auto Focus", isOn: $isAutoFocus)
                                        .font(.system(size: 10.5, weight: .bold))
                                        .toggleStyle(SwitchToggleStyle(tint: ProTheme.statusNominal))
                                        .fixedSize()
                                        .onChange(of: isAutoFocus) { _ in updateManualFocus() }
                                }
                                if !isAutoFocus {
                                    Slider(value: $focusPosition, in: 0.0...1.0, step: 0.05)
                                        .tint(ProTheme.statusNominal)
                                        .onChange(of: focusPosition) { _ in updateManualFocus() }
                                }
                            }
                        }
                    }
                    .padding(12)
                    .background(ProTheme.cardBackground)
                    .cornerRadius(10)
                    .overlay(RoundedRectangle(cornerRadius: 10).stroke(ProTheme.borderSubtle, lineWidth: 1))
                }
            }
            .padding(.horizontal)
        }
    }
}

// MARK: - Point Cloud Projection SwiftUI Canvas Component

struct PointCloudVisualizerView: View {
    var trackingManager: MotionAndTrackingManager? = nil
    var showCameraComposition: Bool = false
    let points: [RawPoint3D]
    let isTracking: Bool
    let rotX: Double
    let rotY: Double
    let rotZ: Double // NEW
    let panX: Double
    let panY: Double
    let panZ: Double
    let zoom: Double
    
    // Optional parameters for rendering current position and trajectory
    var cameraPosition: (x: Double, y: Double, z: Double)? = nil
    var trajectory: [RawPoint3D]? = nil
    var showTrajectory: Bool = true
    var showCamera: Bool = true
    
    var body: some View {
        Canvas { context, size in
            let center = CGPoint(x: size.width / 2.0, y: size.height / 2.0)
            
            if !isTracking || points.isEmpty {
                // Render high-tech diagnostic grid lines
                let gridColor = Color.cyan.opacity(0.15)
                context.stroke(
                    Path { path in
                        // Vertical grid
                        for x in stride(from: 20.0, to: size.width, by: 40.0) {
                            path.move(to: CGPoint(x: x, y: 0))
                            path.addLine(to: CGPoint(x: x, y: size.height))
                        }
                        // Horizontal grid
                        for y in stride(from: 20.0, to: size.height, by: 40.0) {
                            path.move(to: CGPoint(x: 0, y: y))
                            path.addLine(to: CGPoint(x: size.width, y: y))
                        }
                    },
                    with: .color(gridColor),
                    lineWidth: 0.5
                )
                
                // Overlay text
                context.draw(
                    Text("IMU GYRO RADAR DETECTOR")
                        .font(.caption2)
                        .fontWeight(.black)
                        .foregroundColor(.cyan.opacity(0.4)),
                    at: center
                )
                return
            }
            let maxPoints = 5000
            let pointsToRender: [RawPoint3D]
            if points.count > maxPoints {
                let step = points.count / maxPoints
                var temp: [RawPoint3D] = []
                temp.reserveCapacity(maxPoints)
                for i in stride(from: 0, to: points.count, by: step) {
                    temp.append(points[i])
                }
                pointsToRender = temp
            } else {
                pointsToRender = points
            }
            
            if showCameraComposition, let trackingManager = trackingManager, let frame = trackingManager.arSession.currentFrame {
                let orientation: UIInterfaceOrientation
                if let windowScene = UIApplication.shared.connectedScenes.first as? UIWindowScene {
                    orientation = windowScene.interfaceOrientation
                } else {
                    orientation = .portrait
                }
                
                // Cache offsets for fast calculation
                let offX = Float(RigSettings.originOffsetX)
                let offY = Float(RigSettings.originOffsetY)
                let offZ = Float(RigSettings.originOffsetZ)
                let yawOffsetRad = RigSettings.originOffsetYaw * (.pi / 180.0)
                let cosYaw = Float(cos(-yawOffsetRad))
                let sinYaw = Float(sin(-yawOffsetRad))
                
                var greenPath = Path()
                
                for pt in pointsToRender {
                    // 1. Transform from aligned space back to raw ARKit world space
                    let dx = pt.x - offX
                    let dy = pt.y - offY
                    let dz = pt.z - offZ
                    
                    let rx = dx * cosYaw - dz * sinYaw
                    let rz = dx * sinYaw + dz * cosYaw
                    
                    let rawPoint = simd_float3(Float(rx), Float(dy), Float(rz))
                    
                    // 2. Project using actual ARKit camera lens matrix (includes lens distortion)
                    let proj = frame.camera.projectPoint(rawPoint, orientation: orientation, viewportSize: size)
                    
                    // Rapid viewport bounds check to ignore off-screen projections
                    guard proj.x >= 0 && proj.x <= size.width && proj.y >= 0 && proj.y <= size.height else {
                        continue
                    }
                    
                    // Filter: only show green points (within 1.8m) in composition mode
                    let camPos = frame.camera.transform.columns.3
                    let deltaX = rawPoint.x - camPos.x
                    let deltaY = rawPoint.y - camPos.y
                    let deltaZ = rawPoint.z - camPos.z
                    let distSq = deltaX*deltaX + deltaY*deltaY + deltaZ*deltaZ
                    
                    if distSq <= 3.24 { // 1.8m
                        let rect = CGRect(x: proj.x - 0.75, y: proj.y - 0.75, width: 1.5, height: 1.5) // Slightly larger points for composition visibility!
                        greenPath.addRect(rect)
                    }
                }
                
                context.fill(greenPath, with: .color(Color.green.opacity(0.85)))
                
                // Draw Trajectory Path if requested (disabled in camera composition mode to avoid cluttering the camera view)
                if !showCameraComposition, showTrajectory, let pathPoints = trajectory, pathPoints.count > 1 {
                    context.stroke(
                        Path { path in
                            var hasMoved = false
                            for pt in pathPoints {
                                let dx = pt.x - offX
                                let dy = pt.y - offY
                                let dz = pt.z - offZ
                                let rx = dx * cosYaw - dz * sinYaw
                                let rz = dx * sinYaw + dz * cosYaw
                                
                                let rawPoint = simd_float3(Float(rx), Float(dy), Float(rz))
                                let proj = frame.camera.projectPoint(rawPoint, orientation: orientation, viewportSize: size)
                                
                                if proj.x >= 0 && proj.x <= size.width && proj.y >= 0 && proj.y <= size.height {
                                    if !hasMoved {
                                        path.move(to: proj)
                                        hasMoved = true
                                    } else {
                                        path.addLine(to: proj)
                                    }
                                }
                            }
                        },
                        with: .color(Color.yellow.opacity(0.9)),
                        lineWidth: 2.0
                    )
                }
                
            } else {
                // FALLBACK to standard manual projection loop (3D orthographic Orbit/Pan/Zoom viewport)
                let origin3D = (x: 0.0, y: 0.0, z: 0.0)
                let projectedOrigin = project(point: origin3D, center: center, rotX: rotX, rotY: rotY, rotZ: rotZ)
                
                if projectedOrigin.x >= 0 && projectedOrigin.x <= size.width && projectedOrigin.y >= 0 && projectedOrigin.y <= size.height {
                    let axes = [
                        (pt: (x: 0.5, y: 0.0, z: 0.0), col: Color.red),   // X - Red
                        (pt: (x: 0.0, y: 0.5, z: 0.0), col: Color.green), // Y - Green
                        (pt: (x: 0.0, y: 0.0, z: 0.5), col: Color.blue)   // Z - Blue
                    ]
                    
                    for ax in axes {
                        let projPt = project(point: ax.pt, center: center, rotX: rotX, rotY: rotY, rotZ: rotZ)
                        if projPt.x >= 0 && projPt.x <= size.width && projPt.y >= 0 && projPt.y <= size.height {
                            context.stroke(
                                Path { path in
                                    path.move(to: projectedOrigin)
                                    path.addLine(to: projPt)
                                },
                                with: .color(ax.col.opacity(0.7)),
                                lineWidth: 2.0
                            )
                        }
                    }
                }
                
                var greenPath = Path()
                var yellowPath = Path()
                var redPath = Path()
                
                for pt in pointsToRender {
                    let pt3D = (x: Double(pt.x), y: Double(pt.y), z: Double(pt.z))
                    let proj = project(point: pt3D, center: center, rotX: rotX, rotY: rotY, rotZ: rotZ)
                    
                    guard proj.x >= 0 && proj.x <= size.width && proj.y >= 0 && proj.y <= size.height else {
                        continue
                    }
                    
                    var pointColorType = 0
                    if let cam = cameraPosition {
                        let dx = Double(pt.x) - cam.x
                        let dy = Double(pt.y) - cam.y
                        let dz = Double(pt.z) - cam.z
                        let distSq = dx*dx + dy*dy + dz*dz
                        
                        if distSq <= 3.24 {
                            pointColorType = 0
                        } else if distSq <= 10.24 {
                            pointColorType = 1
                        } else {
                            pointColorType = 2
                        }
                    } else {
                        let distFromOriginSq = pt3D.x*pt3D.x + pt3D.y*pt3D.y + pt3D.z*pt3D.z
                        if distFromOriginSq <= 4.0 {
                            pointColorType = 0
                        } else if distFromOriginSq <= 16.0 {
                            pointColorType = 1
                        } else {
                            pointColorType = 2
                        }
                    }
                    
                    let rect = CGRect(x: proj.x - 0.375, y: proj.y - 0.375, width: 0.75, height: 0.75)
                    if pointColorType == 0 {
                        greenPath.addRect(rect)
                    } else if !showCameraComposition {
                        if pointColorType == 1 {
                            yellowPath.addRect(rect)
                        } else {
                            redPath.addRect(rect)
                        }
                    }
                }
                
                context.fill(greenPath, with: .color(Color.green.opacity(0.8)))
                context.fill(yellowPath, with: .color(Color.yellow.opacity(0.8)))
                context.fill(redPath, with: .color(Color.red.opacity(0.8)))
                
                if showTrajectory, let pathPoints = trajectory, pathPoints.count > 1 {
                    context.stroke(
                        Path { path in
                            let firstPt = pathPoints[0]
                            let projFirst = project(point: (x: Double(firstPt.x), y: Double(firstPt.y), z: Double(firstPt.z)), center: center, rotX: rotX, rotY: rotY, rotZ: rotZ)
                            if projFirst.x >= 0 && projFirst.x <= size.width && projFirst.y >= 0 && projFirst.y <= size.height {
                                path.move(to: projFirst)
                            }
                            
                            for i in 1..<pathPoints.count {
                                let pt = pathPoints[i]
                                let proj = project(point: (x: Double(pt.x), y: Double(pt.y), z: Double(pt.z)), center: center, rotX: rotX, rotY: rotY, rotZ: rotZ)
                                if proj.x >= 0 && proj.x <= size.width && proj.y >= 0 && proj.y <= size.height {
                                    if i == 1 || path.isEmpty {
                                        path.move(to: proj)
                                    } else {
                                        path.addLine(to: proj)
                                    }
                                }
                            }
                        },
                        with: .color(Color.yellow.opacity(0.85)),
                        lineWidth: 1.5
                    )
                }
                
                if showCamera, let camPos = cameraPosition {
                    let projCam = project(point: camPos, center: center, rotX: rotX, rotY: rotY, rotZ: rotZ)
                    if projCam.x >= 0 && projCam.x <= size.width && projCam.y >= 0 && projCam.y <= size.height {
                        let outerRect = CGRect(x: projCam.x - 7, y: projCam.y - 7, width: 14, height: 14)
                        let innerRect = CGRect(x: projCam.x - 3, y: projCam.y - 3, width: 6, height: 6)
                        context.stroke(Path(ellipseIn: outerRect), with: .color(.yellow), lineWidth: 1.5)
                        context.fill(Path(ellipseIn: innerRect), with: .color(.red))
                    }
                }
            }
        }
    }
    
    // 3D Perspective Projection Mathematics
    private func project(point: (x: Double, y: Double, z: Double), center: CGPoint, rotX: Double, rotY: Double, rotZ: Double) -> CGPoint {
        // Shift point by panning coordinates (including depth Z axis)
        let px = point.x - panX
        let py = point.y - panY
        let pz = point.z - panZ
        
        // Map ARKit space (Y-up) to photogrammetry/GIS space (Z-up)
        // rx = East (X)
        // ry = North (-Z)
        // rz = Up (Y)
        let rx = px
        let ry = -pz
        let rz = py
        
        let finalRotX = rotX - Double.pi / 2.0 // Apply -90 degree offset globally around X-axis for horizontal alignment
        
        // 1. Rotate around vertical axis Z (rz) by yaw (rotY)
        let cosY = cos(rotY)
        let sinY = sin(rotY)
        let x1 = rx * cosY - ry * sinY
        let y1 = rx * sinY + ry * cosY
        
        // 2. Rotate around horizontal axis X (rx) by pitch (rotX)
        let cosX = cos(finalRotX)
        let sinX = sin(finalRotX)
        let z2 = rz * cosX - y1 * sinX  // Screen vertical coordinate
        let depth2 = rz * sinX + y1 * cosX // Screen depth coordinate
        
        // 3. Rotate in the screen plane (x1, z2) by roll (rotZ)
        let cosZ = cos(rotZ)
        let sinZ = sin(rotZ)
        let x2 = x1 * cosZ - z2 * sinZ
        let z3 = x1 * sinZ + z2 * cosZ
        
        // 4. Perspective Projection
        let fov = 3.0 // Focus distance/zoom
        let distance = 4.0 // Distance from camera
        let zoomAmount = 140.0 * zoom
        
        // Guard against points behind camera (depth2 <= -distance) to avoid division by zero or artifacts
        guard depth2 > -distance else {
            return CGPoint(x: -9999.0, y: -9999.0)
        }
        
        let scale = fov / (distance + depth2)
        let screenX = center.x + CGFloat(x2 * scale * zoomAmount)
        let screenY = center.y - CGFloat(z3 * scale * zoomAmount)
        
        return CGPoint(x: screenX, y: screenY)
    }
}

// MARK: - Core UI Design Cards

struct SensorCard: View {
    let title: String
    let icon: String
    let color: Color
    let content: [SensorRow]
    
    var body: some View {
        VStack(alignment: .leading, spacing: 8) {
            HStack(spacing: 6) {
                Image(systemName: icon)
                    .font(.footnote)
                    .foregroundColor(color)
                Text(title)
                    .font(.caption2)
                    .fontWeight(.black)
                    .foregroundColor(.gray)
                Spacer()
            }
            Divider()
                .background(Color.gray.opacity(0.3))
            
            VStack(spacing: 5) {
                ForEach(content, id: \.self) { row in
                    HStack {
                        Text(row.label)
                            .font(.caption2)
                            .foregroundColor(.gray)
                        Spacer()
                        Text(row.value)
                            .font(.caption2)
                            .fontWeight(.bold)
                            .foregroundColor(.white)
                    }
                }
            }
        }
        .padding()
        .background(Color(red: 0.05, green: 0.08, blue: 0.16))
        .cornerRadius(14)
        .overlay(
            RoundedRectangle(cornerRadius: 14)
                .stroke(Color.gray.opacity(0.15), lineWidth: 1)
        )
    }
}

struct SensorRow: Hashable {
    let label: String
    let value: String
}

// Transparent multi-touch receiver for 1-finger orbit, 2-finger panning, and pinch zoom
struct MultiTouchGestureOverlay: UIViewRepresentable {
    @Binding var rotX: Double
    @Binding var rotY: Double
    @Binding var panX: Double
    @Binding var panY: Double
    @Binding var panZ: Double
    @Binding var zoom: Double
    var onInteractionBegan: (() -> Void)? = nil
    
    class Coordinator: NSObject, UIGestureRecognizerDelegate {
        var parent: MultiTouchGestureOverlay
        
        init(_ parent: MultiTouchGestureOverlay) {
            self.parent = parent
        }
        
        func gestureRecognizer(_ gestureRecognizer: UIGestureRecognizer, shouldRecognizeSimultaneouslyWith otherGestureRecognizer: UIGestureRecognizer) -> Bool {
            return true
        }
        
        @objc func handlePan(_ gesture: UIPanGestureRecognizer) {
            // Traverse view hierarchy to find parent UIScrollView and intercept scrolling
            var currentView = gesture.view
            var parentScroll: UIScrollView? = nil
            while currentView != nil {
                if let sv = currentView as? UIScrollView {
                    parentScroll = sv
                    break
                }
                currentView = currentView?.superview
            }
            
            switch gesture.state {
            case .began:
                parentScroll?.isScrollEnabled = false // Lock scrolling!
                parent.onInteractionBegan?() // Disable auto-follow
            case .changed:
                let translation = gesture.translation(in: gesture.view)
                if gesture.numberOfTouches == 1 {
                    parent.rotY += Double(translation.x) * 0.005
                    parent.rotX += Double(translation.y) * 0.005
                } else if gesture.numberOfTouches == 2 {
                    let cosY = cos(parent.rotY)
                    let sinY = sin(parent.rotY)
                    let scale = 0.005 / parent.zoom
                    parent.panX -= Double(translation.x) * cosY * scale
                    parent.panZ -= Double(translation.x) * sinY * scale
                    parent.panY += Double(translation.y) * scale
                }
                gesture.setTranslation(.zero, in: gesture.view)
            case .ended, .cancelled:
                parentScroll?.isScrollEnabled = true // Restore scrolling!
            default:
                break
            }
        }
        
        @objc func handlePinch(_ gesture: UIPinchGestureRecognizer) {
            parent.zoom *= Double(gesture.scale)
            parent.zoom = max(0.2, min(5.0, parent.zoom))
            gesture.scale = 1.0
        }

        @objc func handleDoubleTap(_ gesture: UITapGestureRecognizer) {
            parent.rotX = -0.4
            parent.rotY = -0.6
            parent.panX = 0.0
            parent.panY = 0.0
            parent.panZ = 0.0
            parent.zoom = 1.0
            parent.onInteractionBegan?()
        }
    }
    
    func makeCoordinator() -> Coordinator {
        Coordinator(self)
    }
    
    func makeUIView(context: Context) -> UIView {
        let view = UIView()
        view.backgroundColor = .clear
        
        let panGesture = UIPanGestureRecognizer(target: context.coordinator, action: #selector(Coordinator.handlePan(_:)))
        panGesture.minimumNumberOfTouches = 1
        panGesture.maximumNumberOfTouches = 2
        panGesture.delegate = context.coordinator
        view.addGestureRecognizer(panGesture)
        
        let pinchGesture = UIPinchGestureRecognizer(target: context.coordinator, action: #selector(Coordinator.handlePinch(_:)))
        view.addGestureRecognizer(pinchGesture)
        
        let doubleTapGesture = UITapGestureRecognizer(target: context.coordinator, action: #selector(Coordinator.handleDoubleTap(_:)))
        doubleTapGesture.numberOfTapsRequired = 2
        view.addGestureRecognizer(doubleTapGesture)
        
        return view
    }
    
    func updateUIView(_ uiView: UIView, context: Context) {}
}

struct TelemetryRow: View {
    let label: String
    let value: String
    let highlight: Color
    
    var body: some View {
        HStack {
            Text(label)
                .font(.system(size: 10.5, weight: .bold, design: .monospaced))
                .foregroundColor(.gray)
            Spacer()
            Text(value)
                .font(.system(size: 11, weight: .black, design: .monospaced))
                .foregroundColor(highlight)
        }
        .padding(.horizontal, 12)
        .padding(.vertical, 8)
    }
}

// SwiftUI wrapper for ARKit live camera preview during active runs
struct ARPreviewContainer: UIViewRepresentable {
    let trackingManager: MotionAndTrackingManager
    
    func makeUIView(context: Context) -> ARSCNView {
        return trackingManager.persistentARView
    }
    
    func updateUIView(_ uiView: ARSCNView, context: Context) {}
}
