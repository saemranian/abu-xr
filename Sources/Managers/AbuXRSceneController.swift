import Foundation
import RealityKit
import ARKit
import Combine
import UIKit
import WebKit
import simd

struct AbuXRBridgeCommand: Decodable {
    let action: String
    let targetId: String?
    let source: String?
}

struct AbuXRManifest: Decodable {
    let schemaVersion: String
    let pageId: String
    let username: String?
    let title: String
    let sceneMode: String?
    let has3dgsLayers: Bool?
    let isMeshOnlyScene: Bool
    let directUsdzUrl: String?
    let scaleMode: String?
    let polygonLayers: [PolygonLayer]
    let webOverlayUrl: String?

    struct PolygonLayer: Decodable {
        let id: String
        let usdPrimName: String?
        let name: String
        let geometry: String
        let url: String?
        let isVisible: Bool
    }
}

struct AbuXRLayerItem: Identifiable, Equatable {
    let id: String
    let usdPrimName: String
    let name: String
    var isVisible: Bool
}

@MainActor
final class AbuXRSceneController: ObservableObject {
    @Published var isLoading = false
    @Published var loadingMessage = "Loading scene..."
    @Published var errorMessage: String?
    @Published var sceneTitle = "Abu XR"
    @Published var trackingStatus = "Scanning surface"
    @Published var isPlaced = false
    @Published var hasActiveScene = false
    @Published var scaleMode: AbuXRScaleMode = .fit
    @Published var occlusionEnabled = true
    @Published var layers: [AbuXRLayerItem] = []
    @Published var webOverlayURL: URL?

    private weak var arView: ARView?
    private weak var webView: WKWebView?
    private var rootAnchor: AnchorEntity?
    private var manipulationContainer: ModelEntity?
    private var modelRootEntity: Entity?
    private var layerEntities: [String: Entity] = [:]
    private var activeLoadTokens: [UUID: AnyCancellable] = [:]
    private var activeLoadTask: Task<Void, Never>?
    private var isTimelinePlaying = true
    private var isPaused = false

    func attachARView(_ view: ARView) {
        self.arView = view
        configureARSession(resetTracking: false)
    }

    func attachOverlayWebView(_ webView: WKWebView) {
        self.webView = webView
        pushStateToWebOverlay()
    }

    func configureARSession(resetTracking: Bool) {
        guard let arView else { return }
        guard ARWorldTrackingConfiguration.isSupported else {
            trackingStatus = "AR tracking unavailable"
            return
        }

        let config = ARWorldTrackingConfiguration()
        config.planeDetection = [.horizontal, .vertical]
        config.environmentTexturing = .automatic
        if ARWorldTrackingConfiguration.supportsSceneReconstruction(.mesh) {
            config.sceneReconstruction = .mesh
        }
        if ARWorldTrackingConfiguration.supportsFrameSemantics(.personSegmentationWithDepth) {
            config.frameSemantics.insert(.personSegmentationWithDepth)
        }

        if occlusionEnabled {
            arView.environment.sceneUnderstanding.options.insert([.occlusion, .receivesLighting])
        } else {
            arView.environment.sceneUnderstanding.options.remove([.occlusion, .receivesLighting])
        }

        let options: ARSession.RunOptions = resetTracking ? [.resetTracking, .removeExistingAnchors] : []
        arView.session.run(config, options: options)
        isPaused = false
    }

    func pauseSession() {
        isPaused = true
        arView?.session.pause()
    }

    func resumeIfNeeded() {
        guard hasActiveScene || arView != nil else { return }
        if isPaused {
            configureARSession(resetTracking: false)
        }
    }

    func toggleOcclusion() {
        occlusionEnabled.toggle()
        if let arView {
            if occlusionEnabled {
                arView.environment.sceneUnderstanding.options.insert([.occlusion, .receivesLighting])
            } else {
                arView.environment.sceneUnderstanding.options.remove([.occlusion, .receivesLighting])
            }
        }
        pushStateToWebOverlay()
    }

    func setScaleMode(_ mode: AbuXRScaleMode) {
        scaleMode = mode
        if let container = manipulationContainer {
            if mode == .oneToOne {
                container.scale = SIMD3<Float>(repeating: 1.0)
            }
        }
        installContainerGestures()
        pushStateToWebOverlay()
    }

    func loadTarget(_ target: AbuXRLaunchTarget) {
        activeLoadTask?.cancel()
        activeLoadTokens.removeAll()
        errorMessage = nil
        scaleMode = target.scaleMode
        if let title = target.title, !title.isEmpty {
            sceneTitle = title
        }

        activeLoadTask = Task {
            await executeLoadTarget(target)
        }
    }

    private func executeLoadTarget(_ target: AbuXRLaunchTarget) async {
        isLoading = true
        loadingMessage = "Preparing AR scene..."
        defer { isLoading = false }

        configureARSession(resetTracking: false)

        if let localURL = target.localFileURL {
            do {
                let accessed = localURL.startAccessingSecurityScopedResource()
                let copiedCacheURL = FileManager.default.temporaryDirectory
                    .appendingPathComponent("abuxr_local_\(UUID().uuidString)")
                    .appendingPathExtension("usdz")
                do {
                    try? FileManager.default.removeItem(at: copiedCacheURL)
                    try FileManager.default.copyItem(at: localURL, to: copiedCacheURL)
                    if accessed { localURL.stopAccessingSecurityScopedResource() }
                } catch {
                    if accessed { localURL.stopAccessingSecurityScopedResource() }
                    throw error
                }
                self.layers = []
                self.webOverlayURL = nil
                self.sceneTitle = target.title ?? localURL.deletingPathExtension().lastPathComponent
                try await loadEntityIntoScene(from: copiedCacheURL, manifestLayers: [])
            } catch {
                self.errorMessage = "Could not load local USDZ: \(error.localizedDescription)"
            }
            return
        }

        if let pageId = target.pageId, !pageId.isEmpty {
            var comps = URLComponents(url: target.origin, resolvingAgainstBaseURL: false) ?? URLComponents()
            comps.path = "/api/ar-app-clip/\(pageId)"
            var items: [URLQueryItem] = []
            if let username = target.username, !username.isEmpty {
                items.append(URLQueryItem(name: "u", value: username))
            }
            if let usdz = target.directUsdzURL?.absoluteString {
                items.append(URLQueryItem(name: "usdz", value: usdz))
            }
            if target.scaleMode == .oneToOne {
                items.append(URLQueryItem(name: "scale", value: "1to1"))
            }
            if let title = target.title, !title.isEmpty {
                items.append(URLQueryItem(name: "title", value: title))
            }
            if let testMode = target.meshArTest, !testMode.isEmpty {
                items.append(URLQueryItem(name: "meshArTest", value: testMode))
            }
            comps.queryItems = items.isEmpty ? nil : items

            if let manifestURL = comps.url {
                do {
                    loadingMessage = "Fetching Abu Page manifest..."
                    let (data, _) = try await URLSession.shared.data(from: manifestURL)
                    let manifest = try JSONDecoder().decode(AbuXRManifest.self, from: data)
                    self.sceneTitle = manifest.title
                    if let modeStr = manifest.scaleMode, let resolved = AbuXRScaleMode(rawValue: modeStr) {
                        self.scaleMode = resolved
                    }
                    if let overlayStr = manifest.webOverlayUrl, let overlayURL = URL(string: overlayStr) {
                        self.webOverlayURL = overlayURL
                    } else {
                        self.webOverlayURL = nil
                    }

                    self.layers = manifest.polygonLayers.map {
                        AbuXRLayerItem(
                            id: $0.id,
                            usdPrimName: $0.usdPrimName ?? Self.sanitizeUsdPrimSegment($0.id),
                            name: $0.name,
                            isVisible: $0.isVisible
                        )
                    }

                    if let usdzStr = manifest.directUsdzUrl ?? target.directUsdzURL?.absoluteString,
                       let remoteUsdzURL = URL(string: usdzStr) {
                        loadingMessage = "Downloading 3D asset..."
                        let cachedURL = try await downloadRemoteUSDZ(from: remoteUsdzURL)
                        try await loadEntityIntoScene(from: cachedURL, manifestLayers: self.layers)
                    } else if manifest.has3dgsLayers == true {
                        self.errorMessage = "This scene uses 3D Gaussian Splats (native Metal 3DGS lands in Phase 2)."
                    } else {
                        self.errorMessage = "This page does not have an exported USDZ mesh yet."
                    }
                    return
                } catch {
                    if target.directUsdzURL == nil {
                        self.errorMessage = "Manifest error: \(error.localizedDescription)"
                        return
                    }
                }
            }
        }

        if let directUsdz = target.directUsdzURL {
            do {
                loadingMessage = "Downloading USDZ..."
                self.layers = []
                self.webOverlayURL = nil
                let cachedURL = try await downloadRemoteUSDZ(from: directUsdz)
                try await loadEntityIntoScene(from: cachedURL, manifestLayers: [])
            } catch {
                self.errorMessage = "Failed to load USDZ: \(error.localizedDescription)"
            }
        }
    }

    private func downloadRemoteUSDZ(from remoteURL: URL) async throws -> URL {
        let (localTmpURL, _) = try await URLSession.shared.download(from: remoteURL)
        let usdzCacheURL = FileManager.default.temporaryDirectory
            .appendingPathComponent("abuxr_\(UUID().uuidString)")
            .appendingPathExtension("usdz")
        try? FileManager.default.removeItem(at: usdzCacheURL)
        try FileManager.default.moveItem(at: localTmpURL, to: usdzCacheURL)
        return usdzCacheURL
    }

    private func loadEntityIntoScene(from fileURL: URL, manifestLayers: [AbuXRLayerItem]) async throws {
        guard let arView else {
            throw NSError(domain: "AbuXR", code: 1, userInfo: [NSLocalizedDescriptionKey: "ARView not attached"])
        }

        loadingMessage = "Building RealityKit scene..."
        let loadedEntity = try await loadEntityCompat(contentsOf: fileURL)

        let container = ModelEntity()
        container.name = "AbuXRManipulationRoot"
        container.addChild(loadedEntity)
        container.generateCollisionShapes(recursive: true)

        let anchor = AnchorEntity(plane: .horizontal, classification: .any, minimumBounds: [0.15, 0.15])
        anchor.addChild(container)

        arView.scene.anchors.removeAll()
        arView.scene.addAnchor(anchor)

        self.rootAnchor = anchor
        self.manipulationContainer = container
        self.modelRootEntity = loadedEntity
        self.hasActiveScene = true
        self.isPlaced = true
        self.trackingStatus = "Anchored"

        indexLayerEntities(loadedEntity: loadedEntity, manifestLayers: manifestLayers)
        installContainerGestures()

        loadedEntity.availableAnimations.forEach { anim in
            loadedEntity.playAnimation(anim.repeat())
        }
        isTimelinePlaying = true
        pushStateToWebOverlay()
    }

    private func loadEntityCompat(contentsOf url: URL) async throws -> Entity {
        try await withCheckedThrowingContinuation { continuation in
            let token = UUID()
            var resumed = false
            let cancellable = Entity.loadAsync(contentsOf: url)
                .receive(on: DispatchQueue.main)
                .sink(
                    receiveCompletion: { [weak self] completion in
                        if case let .failure(error) = completion, !resumed {
                            resumed = true
                            continuation.resume(throwing: error)
                        }
                        self?.activeLoadTokens.removeValue(forKey: token)
                    },
                    receiveValue: { [weak self] entity in
                        if !resumed {
                            resumed = true
                            continuation.resume(returning: entity)
                        }
                        self?.activeLoadTokens.removeValue(forKey: token)
                    }
                )
            self.activeLoadTokens[token] = cancellable
        }
    }

    private func installContainerGestures() {
        guard let arView, let container = manipulationContainer else { return }
        for gr in (arView.gestureRecognizers ?? []) where gr is EntityGestureRecognizer {
            arView.removeGestureRecognizer(gr)
        }
        if scaleMode == .oneToOne {
            arView.installGestures([.translation, .rotation], for: container)
        } else {
            arView.installGestures([.translation, .rotation, .scale], for: container)
        }
    }

    private func indexLayerEntities(loadedEntity: Entity, manifestLayers: [AbuXRLayerItem]) {
        layerEntities.removeAll()
        if manifestLayers.isEmpty {
            layerEntities["primary"] = loadedEntity
            return
        }
        for item in manifestLayers {
            if let matched = findEntity(named: item.usdPrimName, in: loadedEntity)
                ?? findEntity(named: item.name, in: loadedEntity) {
                matched.isEnabled = item.isVisible
                layerEntities[item.id] = matched
            }
        }
        if layerEntities.isEmpty, let first = manifestLayers.first {
            layerEntities[first.id] = loadedEntity
        }
    }

    private func findEntity(named targetName: String, in entity: Entity) -> Entity? {
        if entity.name == targetName {
            return entity
        }
        for child in entity.children {
            if let found = findEntity(named: targetName, in: child) {
                return found
            }
        }
        return nil
    }

    func toggleLayerVisibility(layerId: String) {
        guard let index = layers.firstIndex(where: { $0.id == layerId }) else { return }
        layers[index].isVisible.toggle()
        let nextVisible = layers[index].isVisible
        layerEntities[layerId]?.isEnabled = nextVisible
        pushStateToWebOverlay()
    }

    func recenterModel() {
        guard let arView, let container = manipulationContainer else { return }
        let center = CGPoint(x: arView.bounds.midX, y: arView.bounds.midY)
        if let hit = arView.raycast(from: center, allowing: .estimatedPlane, alignment: .horizontal).first {
            moveRootAnchor(to: hit.worldTransform)
            trackingStatus = "Anchored"
        } else if let cam = arView.session.currentFrame?.camera {
            var translation = matrix_identity_float4x4
            translation.columns.3 = SIMD4<Float>(0, -0.35, -1.35, 1)
            let worldTransform = simd_mul(cam.transform, translation)
            moveRootAnchor(to: worldTransform)
            container.transform.translation = .zero
            trackingStatus = "Placed in view"
        }
        pushStateToWebOverlay()
    }

    func clearScene() {
        activeLoadTask?.cancel()
        activeLoadTokens.removeAll()
        arView?.scene.anchors.removeAll()
        rootAnchor = nil
        manipulationContainer = nil
        modelRootEntity = nil
        layerEntities.removeAll()
        layers = []
        webOverlayURL = nil
        hasActiveScene = false
        isPlaced = false
        errorMessage = nil
        sceneTitle = "Abu XR"
        trackingStatus = "Ready"
    }

    func handleTap(at point: CGPoint) {
        guard let arView else { return }
        if let hitEntity = arView.entity(at: point) {
            hitEntity.isEnabled.toggle()
            DispatchQueue.main.asyncAfter(deadline: .now() + 0.12) {
                hitEntity.isEnabled = true
            }
            return
        }
        if let result = arView.raycast(from: point, allowing: .estimatedPlane, alignment: .horizontal).first {
            moveRootAnchor(to: result.worldTransform)
            trackingStatus = "Anchored"
            pushStateToWebOverlay()
        }
    }

    private func moveRootAnchor(to worldTransform: simd_float4x4) {
        guard let arView, let container = manipulationContainer else { return }
        let newAnchor = AnchorEntity(world: worldTransform)
        container.removeFromParent()
        container.position = .zero
        newAnchor.addChild(container)
        arView.scene.anchors.removeAll()
        arView.scene.addAnchor(newAnchor)
        self.rootAnchor = newAnchor
        self.isPlaced = true
    }

    func handleWebCommand(_ command: AbuXRBridgeCommand) {
        switch command.action {
        case "toggle_layer_visibility":
            if let id = command.targetId {
                if let idx = layers.firstIndex(where: { $0.id == id }) {
                    layers[idx].isVisible.toggle()
                    layerEntities[id]?.isEnabled = layers[idx].isVisible
                } else {
                    layerEntities[id]?.isEnabled.toggle()
                }
            }
        case "show_layer":
            if let id = command.targetId {
                if let idx = layers.firstIndex(where: { $0.id == id }) {
                    layers[idx].isVisible = true
                }
                layerEntities[id]?.isEnabled = true
            }
        case "hide_layer":
            if let id = command.targetId {
                if let idx = layers.firstIndex(where: { $0.id == id }) {
                    layers[idx].isVisible = false
                }
                layerEntities[id]?.isEnabled = false
            }
        case "timeline_toggle", "timeline_play", "timeline_pause":
            if command.action == "timeline_play" {
                isTimelinePlaying = true
            } else if command.action == "timeline_pause" {
                isTimelinePlaying = false
            } else {
                isTimelinePlaying.toggle()
            }
            if let root = modelRootEntity {
                if isTimelinePlaying {
                    root.availableAnimations.forEach { root.playAnimation($0.repeat()) }
                } else {
                    root.stopAllAnimations()
                }
            }
        case "recenter":
            recenterModel()
        case "set_scale_mode":
            if let target = command.targetId, let mode = AbuXRScaleMode(rawValue: target) {
                setScaleMode(mode)
            }
        case "exit-xr":
            clearScene()
        case "link":
            if let target = command.targetId, let url = URL(string: target) {
                UIApplication.shared.open(url)
            }
        default:
            break
        }
        pushStateToWebOverlay()
    }

    func pushStateToWebOverlay() {
        guard let webView else { return }
        let hidden = layers.filter { !$0.isVisible }.map { $0.id }
        let payload: [String: Any] = [
            "trackingState": trackingStatus,
            "scaleMode": scaleMode.rawValue,
            "occlusionEnabled": occlusionEnabled,
            "hiddenLayerIds": hidden
        ]
        guard let data = try? JSONSerialization.data(withJSONObject: payload),
              let json = String(data: data, encoding: .utf8) else { return }
        let js = "window.__abuXrReceiveNativeState && window.__abuXrReceiveNativeState(\(json));"
        webView.evaluateJavaScript(js, completionHandler: nil)
    }

    private static func sanitizeUsdPrimSegment(_ raw: String) -> String {
        let allowed = CharacterSet.alphanumerics.union(CharacterSet(charactersIn: "_"))
        let cleaned = raw.unicodeScalars.map { allowed.contains($0) ? Character($0) : "_" }
        let str = String(cleaned).trimmingCharacters(in: CharacterSet(charactersIn: "_"))
        return str.isEmpty ? "abu_layer_primary" : "abu_layer_\(str)"
    }
}
