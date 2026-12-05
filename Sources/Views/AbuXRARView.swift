import SwiftUI
import RealityKit
import ARKit
import UniformTypeIdentifiers

struct AbuXRARView: View {
    @ObservedObject var coordinator: AbuXRSessionCoordinator
    @ObservedObject var sceneController: AbuXRSceneController

    @State private var urlInputText = ""
    @State private var showFileImporter = false
    @State private var showLayersSheet = false
    @State private var showLauncherSheet = false

    var body: some View {
        ZStack {
            ProTheme.background.ignoresSafeArea()

            // Edge-to-edge RealityKit Camera & AR World Viewport
            AbuXRRealityKitContainer(sceneController: sceneController)
                .ignoresSafeArea()

            // Transparent Abu Page Web Overlay strip (bottom-only so pinch/rotate/pan on ARView are unobstructed)
            if let overlayURL = sceneController.webOverlayURL, sceneController.hasActiveScene {
                VStack(spacing: 0) {
                    Spacer(minLength: 0)
                    AbuXRWebOverlayBridgeView(
                        url: overlayURL,
                        onAttachWebView: { webView in
                            sceneController.attachOverlayWebView(webView)
                        },
                        onCommand: { command in
                            sceneController.handleWebCommand(command)
                        }
                    )
                    .frame(height: 68)
                }
            }

            if sceneController.hasActiveScene {
                activeSceneOverlay
            } else {
                emptyLauncherOverlay
            }

            if sceneController.isLoading {
                VStack {
                    HStack(spacing: 10) {
                        ProgressView()
                            .tint(ProTheme.accent)
                        Text(sceneController.loadingMessage)
                            .font(.system(size: 13, weight: .semibold))
                            .foregroundColor(ProTheme.textPrimary)
                    }
                    .padding(.horizontal, 16)
                    .padding(.vertical, 10)
                    .background(ProTheme.surface.opacity(0.92), in: Capsule())
                    .overlay(Capsule().stroke(ProTheme.borderSubtle, lineWidth: 1))
                    .padding(.top, 16)
                    Spacer()
                }
            }
        }
        .onAppear {
            if let target = coordinator.pendingLaunchTarget,
               !sceneController.hasActiveScene && !sceneController.isLoading {
                sceneController.loadTarget(target)
            }
        }
        .onChange(of: coordinator.pendingLaunchTarget) { target in
            guard let target else { return }
            sceneController.loadTarget(target)
        }
        .fileImporter(
            isPresented: $showFileImporter,
            allowedContentTypes: [.usdz, UTType(filenameExtension: "usdz") ?? .data],
            allowsMultipleSelection: false
        ) { result in
            if case let .success(urls) = result, let fileURL = urls.first {
                sceneController.openLocalUSDZFromImporter(fileURL: fileURL, coordinator: coordinator)
            }
        }
        .sheet(isPresented: $showLayersSheet) {
            layersDrawerSheet
        }
        .sheet(isPresented: $showLauncherSheet) {
            openSceneSheet
        }
    }

    private var activeSceneOverlay: some View {
        VStack(spacing: 0) {
            // Minimal floating top bar
            HStack(spacing: 10) {
                HStack(spacing: 7) {
                    Circle()
                        .fill(sceneController.isPlaced ? ProTheme.statusNominal : ProTheme.statusWarning)
                        .frame(width: 7, height: 7)
                    Text(sceneController.sceneTitle)
                        .font(.system(size: 13, weight: .semibold))
                        .foregroundColor(ProTheme.textPrimary)
                        .lineLimit(1)
                    Text("·")
                        .foregroundColor(ProTheme.textSecondary)
                    Text(sceneController.trackingStatus)
                        .font(.system(size: 11.5, weight: .medium))
                        .foregroundColor(ProTheme.textSecondary)
                }
                .padding(.horizontal, 12)
                .padding(.vertical, 7)
                .background(ProTheme.pillFill, in: Capsule())
                .overlay(Capsule().stroke(ProTheme.borderSubtle, lineWidth: 1))

                Spacer()

                Button(action: {
                    showLauncherSheet = true
                }) {
                    Image(systemName: "plus")
                        .font(.system(size: 13, weight: .bold))
                        .foregroundColor(ProTheme.textPrimary)
                        .frame(width: 34, height: 34)
                        .background(ProTheme.pillFill, in: Circle())
                        .overlay(Circle().stroke(ProTheme.borderSubtle, lineWidth: 1))
                }

                Button(action: {
                    sceneController.clearScene()
                    coordinator.pendingLaunchTarget = nil
                }) {
                    Image(systemName: "xmark")
                        .font(.system(size: 12, weight: .bold))
                        .foregroundColor(ProTheme.textPrimary)
                        .frame(width: 34, height: 34)
                        .background(ProTheme.pillFill, in: Circle())
                        .overlay(Circle().stroke(ProTheme.borderSubtle, lineWidth: 1))
                }
            }
            .padding(.horizontal, 14)
            .padding(.top, 10)

            if let errorMessage = sceneController.errorMessage {
                Text(errorMessage)
                    .font(.system(size: 12.5, weight: .medium))
                    .foregroundColor(ProTheme.textPrimary)
                    .padding(.horizontal, 14)
                    .padding(.vertical, 9)
                    .background(ProTheme.statusCritical.opacity(0.85), in: RoundedRectangle(cornerRadius: 12))
                    .padding(.horizontal, 16)
                    .padding(.top, 10)
            }

            Spacer()

            // Minimal floating bottom utility dock
            ViewThatFits(in: .horizontal) {
                bottomUtilityDockRow
                ScrollView(.horizontal, showsIndicators: false) {
                    bottomUtilityDockRow
                        .padding(.horizontal, 12)
                }
            }
            .padding(.horizontal, 10)
            .padding(.bottom, sceneController.webOverlayURL == nil ? 16 : 78)
        }
    }

    private var bottomUtilityDockRow: some View {
        HStack(spacing: 6) {
            if sceneController.hasModelAnimation {
                let isExpanded = sceneController.animationState == .disassembled
                    || sceneController.animationState == .disassembling
                let animLabel: String = {
                    switch sceneController.animationState {
                    case .assembled: return "Disassemble"
                    case .disassembling: return "Exploding..."
                    case .disassembled: return "Assemble"
                    case .assembling: return "Assembling..."
                    }
                }()
                let animIcon = isExpanded
                    ? "arrow.down.right.and.arrow.up.left"
                    : "arrow.up.left.and.arrow.down.right"
                Button(action: {
                    sceneController.toggleDisassembleAssemble()
                }) {
                    HStack(spacing: 4) {
                        Image(systemName: animIcon)
                            .font(.system(size: 11.5, weight: .semibold))
                        Text(animLabel)
                            .font(.system(size: 11.5, weight: .semibold))
                    }
                    .foregroundColor(isExpanded ? ProTheme.inkOnAccent : ProTheme.textPrimary)
                    .padding(.horizontal, 10)
                    .frame(height: 34)
                    .background(isExpanded ? ProTheme.accent : ProTheme.pillFill, in: Capsule())
                    .overlay(Capsule().stroke(isExpanded ? ProTheme.accent : ProTheme.borderSubtle, lineWidth: 1))
                }
            }

            Button(action: {
                let next: AbuXRScaleMode = sceneController.scaleMode == .fit ? .oneToOne : .fit
                sceneController.setScaleMode(next)
            }) {
                HStack(spacing: 4) {
                    Image(systemName: sceneController.scaleMode == .oneToOne ? "ruler.fill" : "cube")
                        .font(.system(size: 11.5, weight: .semibold))
                    Text(sceneController.scaleMode.shortLabel)
                        .font(.system(size: 11.5, weight: .semibold))
                }
                .foregroundColor(sceneController.scaleMode == .oneToOne ? ProTheme.inkOnAccent : ProTheme.textPrimary)
                .padding(.horizontal, 10)
                .frame(height: 34)
                .background(
                    sceneController.scaleMode == .oneToOne ? ProTheme.accent : ProTheme.pillFill,
                    in: Capsule()
                )
                .overlay(Capsule().stroke(ProTheme.borderSubtle, lineWidth: 1))
            }

            Button(action: {
                sceneController.toggleOcclusion()
            }) {
                HStack(spacing: 4) {
                    Image(systemName: sceneController.occlusionEnabled ? "eye.fill" : "eye.slash")
                        .font(.system(size: 11.5, weight: .semibold))
                    Text("LiDAR")
                        .font(.system(size: 11.5, weight: .semibold))
                }
                .foregroundColor(sceneController.occlusionEnabled ? ProTheme.inkOnAccent : ProTheme.textSecondary)
                .padding(.horizontal, 10)
                .frame(height: 34)
                .background(sceneController.occlusionEnabled ? ProTheme.accent : ProTheme.pillFill, in: Capsule())
                .overlay(Capsule().stroke(sceneController.occlusionEnabled ? ProTheme.accent : ProTheme.borderSubtle, lineWidth: 1))
            }

            Button(action: {
                sceneController.toggleLightingMatch()
            }) {
                HStack(spacing: 4) {
                    Image(systemName: sceneController.lightingMatchEnabled ? "sun.max.fill" : "sun.max")
                        .font(.system(size: 11.5, weight: .semibold))
                    Text("Light")
                        .font(.system(size: 11.5, weight: .semibold))
                }
                .foregroundColor(sceneController.lightingMatchEnabled ? ProTheme.inkOnAccent : ProTheme.textSecondary)
                .padding(.horizontal, 10)
                .frame(height: 34)
                .background(sceneController.lightingMatchEnabled ? ProTheme.accent : ProTheme.pillFill, in: Capsule())
                .overlay(Capsule().stroke(sceneController.lightingMatchEnabled ? ProTheme.accent : ProTheme.borderSubtle, lineWidth: 1))
            }

            if !sceneController.layers.isEmpty {
                Button(action: {
                    showLayersSheet = true
                }) {
                    HStack(spacing: 4) {
                        Image(systemName: "square.3.layers.3d")
                            .font(.system(size: 11.5, weight: .semibold))
                        Text("Layers")
                            .font(.system(size: 11.5, weight: .semibold))
                    }
                    .foregroundColor(ProTheme.textPrimary)
                    .padding(.horizontal, 10)
                    .frame(height: 34)
                    .background(ProTheme.pillFill, in: Capsule())
                    .overlay(Capsule().stroke(ProTheme.borderSubtle, lineWidth: 1))
                }
            }

            Button(action: {
                sceneController.recenterModel()
            }) {
                HStack(spacing: 4) {
                    Image(systemName: "scope")
                        .font(.system(size: 11.5, weight: .semibold))
                    Text("Recenter")
                        .font(.system(size: 11.5, weight: .semibold))
                }
                .foregroundColor(ProTheme.textPrimary)
                .padding(.horizontal, 10)
                .frame(height: 34)
                .background(ProTheme.pillFill, in: Capsule())
                .overlay(Capsule().stroke(ProTheme.borderSubtle, lineWidth: 1))
            }
        }
    }

    private var emptyLauncherOverlay: some View {
        VStack(spacing: 0) {
            HStack(spacing: 10) {
                AbuBrandMarkView(size: 28)
                VStack(alignment: .leading, spacing: 1) {
                    Text("Abu XR")
                        .font(.system(size: 16, weight: .bold))
                        .foregroundColor(ProTheme.textPrimary)
                    Text("Native ARKit · LiDAR · Live Composite")
                        .font(.system(size: 11.5, weight: .medium))
                        .foregroundColor(ProTheme.textSecondary)
                }
                Spacer()
                InfoHelpButton(topic: .arViewer)
            }
            .padding(.horizontal, 18)
            .padding(.top, 14)

            Spacer()

            VStack(alignment: .leading, spacing: 16) {
                if let errorMessage = sceneController.errorMessage {
                    Text(errorMessage)
                        .font(.system(size: 12.5, weight: .medium))
                        .foregroundColor(ProTheme.textPrimary)
                        .padding(12)
                        .frame(maxWidth: .infinity, alignment: .leading)
                        .background(ProTheme.statusCritical.opacity(0.2), in: RoundedRectangle(cornerRadius: 10))
                        .overlay(RoundedRectangle(cornerRadius: 10).stroke(ProTheme.statusCritical.opacity(0.45), lineWidth: 1))
                }

                VStack(alignment: .leading, spacing: 6) {
                    Text("Open Abu Page or USDZ")
                        .font(.system(size: 15, weight: .semibold))
                        .foregroundColor(ProTheme.textPrimary)
                    Text("Paste an Abu Page URL, page ID, or load a local .usdz model with native LiDAR occlusion.")
                        .font(.system(size: 12.5))
                        .foregroundColor(ProTheme.textSecondary)
                }

                HStack(spacing: 8) {
                    TextField("ahmademranian.dev/abuview/view/... or pageId", text: $urlInputText)
                        .font(.system(size: 13))
                        .foregroundColor(ProTheme.textPrimary)
                        .autocapitalization(.none)
                        .disableAutocorrection(true)
                        .padding(.horizontal, 12)
                        .frame(height: 42)
                        .background(ProTheme.surfaceElevated, in: RoundedRectangle(cornerRadius: 10))
                        .overlay(RoundedRectangle(cornerRadius: 10).stroke(ProTheme.borderSubtle, lineWidth: 1))

                    Button(action: {
                        if coordinator.openPageInput(urlInputText) {
                            UIApplication.shared.sendAction(#selector(UIResponder.resignFirstResponder), to: nil, from: nil, for: nil)
                        }
                    }) {
                        Text("Load")
                            .font(.system(size: 13.5, weight: .bold))
                            .foregroundColor(ProTheme.inkOnAccent)
                            .padding(.horizontal, 16)
                            .frame(height: 42)
                            .background(ProTheme.accent, in: RoundedRectangle(cornerRadius: 10))
                    }
                    .disabled(urlInputText.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty)
                }

                Button(action: {
                    showFileImporter = true
                }) {
                    HStack {
                        Image(systemName: "doc.badge.plus")
                            .font(.system(size: 14, weight: .semibold))
                        Text("Open Local .usdz File")
                            .font(.system(size: 13.5, weight: .semibold))
                        Spacer()
                        Image(systemName: "chevron.right")
                            .font(.system(size: 12, weight: .semibold))
                            .foregroundColor(ProTheme.textSecondary)
                    }
                    .foregroundColor(ProTheme.textPrimary)
                    .padding(.horizontal, 14)
                    .frame(height: 44)
                    .background(ProTheme.surfaceElevated, in: RoundedRectangle(cornerRadius: 10))
                    .overlay(RoundedRectangle(cornerRadius: 10).stroke(ProTheme.borderSubtle, lineWidth: 1))
                }

                if !coordinator.recentScenes.isEmpty {
                    VStack(alignment: .leading, spacing: 8) {
                        Text("Recent")
                            .font(.system(size: 11.5, weight: .semibold))
                            .foregroundColor(ProTheme.textSecondary)

                        ForEach(coordinator.recentScenes.prefix(4)) { recent in
                            Button(action: {
                                if let target = recent.toLaunchTarget() {
                                    coordinator.pendingLaunchTarget = target
                                }
                            }) {
                                HStack(spacing: 10) {
                                    Image(systemName: "arkit")
                                        .font(.system(size: 13, weight: .semibold))
                                        .foregroundColor(ProTheme.accent)
                                    Text(recent.title)
                                        .font(.system(size: 13, weight: .medium))
                                        .foregroundColor(ProTheme.textPrimary)
                                        .lineLimit(1)
                                    Spacer()
                                    Text(recent.scaleRaw == "1to1" ? "1:1" : "Fit")
                                        .font(.system(size: 11, weight: .medium, design: .monospaced))
                                        .foregroundColor(ProTheme.textSecondary)
                                }
                                .padding(.horizontal, 12)
                                .frame(height: 40)
                                .background(ProTheme.surfaceElevated.opacity(0.6), in: RoundedRectangle(cornerRadius: 8))
                            }
                        }
                    }
                }
            }
            .padding(18)
            .background(.ultraThinMaterial, in: RoundedRectangle(cornerRadius: 18))
            .overlay(RoundedRectangle(cornerRadius: 18).stroke(ProTheme.borderSubtle, lineWidth: 1))
            .padding(.horizontal, 16)
            .padding(.bottom, 20)
        }
    }

    private var layersDrawerSheet: some View {
        NavigationView {
            List {
                ForEach(sceneController.layers) { layer in
                    Button(action: {
                        sceneController.toggleLayerVisibility(layerId: layer.id)
                    }) {
                        HStack {
                            Image(systemName: layer.isVisible ? "eye.fill" : "eye.slash")
                                .foregroundColor(layer.isVisible ? ProTheme.accent : ProTheme.textSecondary)
                                .frame(width: 24)
                            VStack(alignment: .leading, spacing: 2) {
                                Text(layer.name)
                                    .font(.system(size: 14, weight: .semibold))
                                    .foregroundColor(ProTheme.textPrimary)
                                Text(layer.geometryLabel)
                                    .font(.system(size: 11.5))
                                    .foregroundColor(ProTheme.textSecondary)
                            }
                            Spacer()
                        }
                    }
                    .listRowBackground(ProTheme.cardBackground)
                }
            }
            .listStyle(.insetGrouped)
            .navigationTitle("Scene Layers")
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .navigationBarTrailing) {
                    Button("Done") { showLayersSheet = false }
                        .foregroundColor(ProTheme.accent)
                }
            }
        }
        .preferredColorScheme(.dark)
    }

    private var openSceneSheet: some View {
        NavigationView {
            VStack(spacing: 16) {
                HStack(spacing: 8) {
                    TextField("Abu Page URL or pageId", text: $urlInputText)
                        .font(.system(size: 13.5))
                        .padding(12)
                        .background(ProTheme.surfaceElevated, in: RoundedRectangle(cornerRadius: 10))
                        .autocapitalization(.none)
                        .disableAutocorrection(true)

                    Button("Load") {
                        if coordinator.openPageInput(urlInputText) {
                            showLauncherSheet = false
                        }
                    }
                    .font(.system(size: 13.5, weight: .bold))
                    .foregroundColor(ProTheme.inkOnAccent)
                    .padding(.horizontal, 16)
                    .frame(height: 44)
                    .background(ProTheme.accent, in: RoundedRectangle(cornerRadius: 10))
                }

                Button(action: {
                    showLauncherSheet = false
                    DispatchQueue.main.asyncAfter(deadline: .now() + 0.25) {
                        showFileImporter = true
                    }
                }) {
                    HStack {
                        Image(systemName: "doc.badge.plus")
                        Text("Choose Local .usdz File")
                        Spacer()
                    }
                    .font(.system(size: 14, weight: .semibold))
                    .foregroundColor(ProTheme.textPrimary)
                    .padding(14)
                    .background(ProTheme.cardBackground, in: RoundedRectangle(cornerRadius: 12))
                }

                Spacer()
            }
            .padding(16)
            .background(ProTheme.background.ignoresSafeArea())
            .navigationTitle("Load AR Scene")
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .navigationBarTrailing) {
                    Button("Close") { showLauncherSheet = false }
                        .foregroundColor(ProTheme.accent)
                }
            }
        }
        .preferredColorScheme(.dark)
    }
}

private extension AbuXRLayerItem {
    var geometryLabel: String {
        "USD Layer · \(usdPrimName)"
    }
}

private extension AbuXRSceneController {
    func openLocalUSDZFromImporter(fileURL: URL, coordinator: AbuXRSessionCoordinator) {
        let target = AbuXRLaunchTarget(
            pageId: nil,
            origin: URL(string: "https://ahmademranian.dev")!,
            username: nil,
            directUsdzURL: nil,
            localFileURL: fileURL,
            title: fileURL.deletingPathExtension().lastPathComponent,
            scaleMode: .fit,
            meshArTest: nil
        )
        coordinator.pendingLaunchTarget = target
    }
}

private struct AbuXRRealityKitContainer: UIViewRepresentable {
    @ObservedObject var sceneController: AbuXRSceneController

    func makeUIView(context: Context) -> ARView {
        let arView = ARView(frame: .zero)
        arView.automaticallyConfigureSession = false

        let pinch = UIPinchGestureRecognizer(target: context.coordinator, action: #selector(Coordinator.handlePinch(_:)))
        pinch.delegate = context.coordinator
        arView.addGestureRecognizer(pinch)

        let rotation = UIRotationGestureRecognizer(target: context.coordinator, action: #selector(Coordinator.handleRotation(_:)))
        rotation.delegate = context.coordinator
        arView.addGestureRecognizer(rotation)

        let pan = UIPanGestureRecognizer(target: context.coordinator, action: #selector(Coordinator.handlePan(_:)))
        pan.minimumNumberOfTouches = 1
        pan.maximumNumberOfTouches = 1
        pan.delegate = context.coordinator
        arView.addGestureRecognizer(pan)

        let tap = UITapGestureRecognizer(target: context.coordinator, action: #selector(Coordinator.handleTap(_:)))
        arView.addGestureRecognizer(tap)

        sceneController.attachARView(arView)
        return arView
    }

    func updateUIView(_ uiView: ARView, context: Context) {}

    func makeCoordinator() -> Coordinator {
        Coordinator(sceneController: sceneController)
    }

    final class Coordinator: NSObject, UIGestureRecognizerDelegate {
        private weak var sceneController: AbuXRSceneController?

        init(sceneController: AbuXRSceneController) {
            self.sceneController = sceneController
        }

        func gestureRecognizer(_ gestureRecognizer: UIGestureRecognizer, shouldRecognizeSimultaneouslyWith otherGestureRecognizer: UIGestureRecognizer) -> Bool {
            let isPinchOrRotateA = gestureRecognizer is UIPinchGestureRecognizer || gestureRecognizer is UIRotationGestureRecognizer
            let isPinchOrRotateB = otherGestureRecognizer is UIPinchGestureRecognizer || otherGestureRecognizer is UIRotationGestureRecognizer
            return isPinchOrRotateA && isPinchOrRotateB
        }

        @objc func handlePinch(_ recognizer: UIPinchGestureRecognizer) {
            let scale = recognizer.scale
            let state = recognizer.state
            Task { @MainActor in
                sceneController?.handlePinch(scale: scale, state: state)
            }
        }

        @objc func handleRotation(_ recognizer: UIRotationGestureRecognizer) {
            let rotation = recognizer.rotation
            let state = recognizer.state
            Task { @MainActor in
                sceneController?.handleRotation(radians: rotation, state: state)
            }
        }

        @objc func handlePan(_ recognizer: UIPanGestureRecognizer) {
            guard let arView = recognizer.view as? ARView else { return }
            let translation = recognizer.translation(in: arView)
            let location = recognizer.location(in: arView)
            let state = recognizer.state
            Task { @MainActor in
                sceneController?.handlePan(translation: translation, location: location, state: state, in: arView)
            }
        }

        @objc func handleTap(_ recognizer: UITapGestureRecognizer) {
            let point = recognizer.location(in: recognizer.view)
            Task { @MainActor in
                sceneController?.handleTap(at: point)
            }
        }
    }
}
