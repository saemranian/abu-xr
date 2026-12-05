import Foundation
import SwiftUI

enum AbuXRMode: Int, CaseIterable, Hashable {
    case ar = 0
    case track = 1
    case live = 2
    case setup = 3
}

enum AbuXRScaleMode: String, Codable, CaseIterable, Identifiable {
    case fit
    case oneToOne = "1to1"

    var id: String { rawValue }

    var shortLabel: String {
        switch self {
        case .fit: return "Fit"
        case .oneToOne: return "1:1"
        }
    }
}

struct AbuXRLaunchTarget: Equatable, Identifiable {
    let id = UUID()
    let pageId: String?
    let origin: URL
    let username: String?
    let directUsdzURL: URL?
    let localFileURL: URL?
    let title: String?
    let scaleMode: AbuXRScaleMode
    let meshArTest: String?

    var canonicalKey: String {
        if let local = localFileURL?.absoluteString { return "local:\(local)" }
        if let pageId = pageId, !pageId.isEmpty { return "page:\(origin.absoluteString):\(pageId)" }
        if let usdz = directUsdzURL?.absoluteString { return "usdz:\(usdz)" }
        return id.uuidString
    }
}

struct AbuXRRecentScene: Codable, Identifiable, Equatable {
    let id: String
    let title: String
    let pageId: String?
    let originString: String
    let username: String?
    let usdzUrlString: String?
    let scaleRaw: String
    let lastOpenedAt: TimeInterval

    func toLaunchTarget() -> AbuXRLaunchTarget? {
        let origin = URL(string: originString) ?? URL(string: "https://ahmademranian.dev")!
        let usdz = usdzUrlString.flatMap { URL(string: $0) }
        return AbuXRLaunchTarget(
            pageId: pageId,
            origin: origin,
            username: username,
            directUsdzURL: usdz,
            localFileURL: nil,
            title: title,
            scaleMode: AbuXRScaleMode(rawValue: scaleRaw) ?? .fit,
            meshArTest: nil
        )
    }
}

@MainActor
final class AbuXRSessionCoordinator: ObservableObject {
    @Published var activeTab: AbuXRMode = .ar
    @Published var pendingLaunchTarget: AbuXRLaunchTarget?
    @Published var recentScenes: [AbuXRRecentScene] = []
    @Published var lastBannerNotice: String?

    private let recentsDefaultsKey = "abuXR.recentScenes.v1"

    init() {
        loadRecentScenes()
    }

    func handleIncomingURL(_ url: URL, trackingManager: MotionAndTrackingManager) {
        guard let target = parseIncomingURL(url) else {
            lastBannerNotice = "Unsupported link format."
            return
        }

        // Single ARSession rule: release tracking camera before RealityKit starts
        if trackingManager.isTrackingActive {
            trackingManager.stopTracking()
        }

        pendingLaunchTarget = target
        saveRecentScene(for: target)
        activeTab = .ar
    }

    func openPageInput(_ rawInput: String, defaultOrigin: String = "https://ahmademranian.dev") -> Bool {
        let trimmed = rawInput.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty else { return false }

        if let url = URL(string: trimmed), url.scheme != nil {
            if let parsed = parseIncomingURL(url) {
                pendingLaunchTarget = parsed
                saveRecentScene(for: parsed)
                activeTab = .ar
                return true
            }
        }

        // Support bare page ID (e.g. page_1234) or username/pageId
        let parts = trimmed.split(separator: "/").map(String.init)
        let origin = URL(string: defaultOrigin)!
        let target: AbuXRLaunchTarget
        if parts.count == 2 {
            target = AbuXRLaunchTarget(
                pageId: parts[1],
                origin: origin,
                username: parts[0],
                directUsdzURL: nil,
                localFileURL: nil,
                title: nil,
                scaleMode: .fit,
                meshArTest: nil
            )
        } else {
            target = AbuXRLaunchTarget(
                pageId: parts.last ?? trimmed,
                origin: origin,
                username: nil,
                directUsdzURL: nil,
                localFileURL: nil,
                title: nil,
                scaleMode: .fit,
                meshArTest: nil
            )
        }

        pendingLaunchTarget = target
        saveRecentScene(for: target)
        activeTab = .ar
        return true
    }

    func openLocalUSDZ(_ fileURL: URL, trackingManager: MotionAndTrackingManager) {
        if trackingManager.isTrackingActive {
            trackingManager.stopTracking()
        }
        let title = fileURL.deletingPathExtension().lastPathComponent
        pendingLaunchTarget = AbuXRLaunchTarget(
            pageId: nil,
            origin: URL(string: "https://ahmademranian.dev")!,
            username: nil,
            directUsdzURL: nil,
            localFileURL: fileURL,
            title: title,
            scaleMode: .fit,
            meshArTest: nil
        )
        activeTab = .ar
    }

    func prepareForTabSwitch(_ nextTab: AbuXRMode, trackingManager: MotionAndTrackingManager, sceneController: AbuXRSceneController) {
        if nextTab == .ar {
            if trackingManager.isTrackingActive {
                trackingManager.stopTracking()
            }
            sceneController.resumeIfNeeded()
        } else if nextTab == .track {
            sceneController.pauseSession()
        } else {
            sceneController.pauseSession()
        }
    }

    func parseIncomingURL(_ url: URL) -> AbuXRLaunchTarget? {
        if url.isFileURL {
            if url.pathExtension.lowercased() == "usdz" {
                return AbuXRLaunchTarget(
                    pageId: nil,
                    origin: URL(string: "https://ahmademranian.dev")!,
                    username: nil,
                    directUsdzURL: nil,
                    localFileURL: url,
                    title: url.deletingPathExtension().lastPathComponent,
                    scaleMode: .fit,
                    meshArTest: nil
                )
            }
            return nil
        }

        guard let components = URLComponents(url: url, resolvingAgainstBaseURL: false) else {
            return nil
        }
        let query = Dictionary(
            (components.queryItems ?? []).compactMap { item -> (String, String)? in
                guard let value = item.value else { return nil }
                return (item.name, value)
            },
            uniquingKeysWith: { first, _ in first }
        )

        let scheme = (components.scheme ?? "").lowercased()
        let scaleMode = AbuXRScaleMode(rawValue: query["scale"] ?? "fit") ?? .fit
        let title = query["title"]?.trimmingCharacters(in: .whitespacesAndNewlines)

        // 1. Custom schemes: abuxr://ar?... or abutrack://ar?...
        if scheme == "abuxr" || scheme == "abutrack" {
            let origin = query["origin"].flatMap { URL(string: $0) } ?? URL(string: "https://ahmademranian.dev")!
            let pageId = query["pageId"] ?? (components.path.split(separator: "/").last.map(String.init))
            let usdz = query["usdz"].flatMap { URL(string: $0) }
            guard (pageId?.isEmpty == false) || usdz != nil else { return nil }
            return AbuXRLaunchTarget(
                pageId: pageId,
                origin: origin,
                username: query["u"],
                directUsdzURL: usdz,
                localFileURL: nil,
                title: title,
                scaleMode: scaleMode,
                meshArTest: query["meshArTest"]
            )
        }

        // 2. Universal Links & Web URLs (https://ahmademranian.dev/ar-open/<pageId>, /abuview/view/<u>/<pageId>, or direct .usdz)
        if scheme == "https" || scheme == "http" {
            var originComps = URLComponents()
            originComps.scheme = components.scheme
            originComps.host = components.host
            originComps.port = components.port
            let origin = originComps.url ?? URL(string: "https://ahmademranian.dev")!

            if url.pathExtension.lowercased() == "usdz" {
                return AbuXRLaunchTarget(
                    pageId: nil,
                    origin: origin,
                    username: nil,
                    directUsdzURL: url,
                    localFileURL: nil,
                    title: url.deletingPathExtension().lastPathComponent,
                    scaleMode: scaleMode,
                    meshArTest: nil
                )
            }

            let parts = components.path.split(separator: "/").map(String.init)
            if parts.count >= 2 && (parts[0] == "ar-open" || (parts[0] == "abuview" && parts[1] == "ar")) {
                let pageId = parts.last
                let usdz = query["usdz"].flatMap { URL(string: $0) }
                return AbuXRLaunchTarget(
                    pageId: pageId,
                    origin: origin,
                    username: query["u"],
                    directUsdzURL: usdz,
                    localFileURL: nil,
                    title: title,
                    scaleMode: scaleMode,
                    meshArTest: query["meshArTest"]
                )
            }

            if parts.count == 3 && parts[0] == "abuview" && parts[1] == "view" {
                return AbuXRLaunchTarget(
                    pageId: parts[2],
                    origin: origin,
                    username: "abutwin-local",
                    directUsdzURL: query["usdz"].flatMap { URL(string: $0) },
                    localFileURL: nil,
                    title: title,
                    scaleMode: scaleMode,
                    meshArTest: query["meshArTest"]
                )
            }

            if parts.count >= 4 && parts[0] == "abuview" && parts[1] == "view" {
                return AbuXRLaunchTarget(
                    pageId: parts[3],
                    origin: origin,
                    username: parts[2],
                    directUsdzURL: query["usdz"].flatMap { URL(string: $0) },
                    localFileURL: nil,
                    title: title,
                    scaleMode: scaleMode,
                    meshArTest: query["meshArTest"]
                )
            }
        }

        return nil
    }

    private func loadRecentScenes() {
        guard let data = UserDefaults.standard.data(forKey: recentsDefaultsKey),
              let decoded = try? JSONDecoder().decode([AbuXRRecentScene].self, from: data) else {
            recentScenes = []
            return
        }
        recentScenes = decoded
    }

    func saveRecentScene(for target: AbuXRLaunchTarget) {
        guard target.localFileURL == nil else { return }
        let entry = AbuXRRecentScene(
            id: target.canonicalKey,
            title: (target.title?.isEmpty == false ? target.title! : (target.pageId ?? "Abu XR Scene")),
            pageId: target.pageId,
            originString: target.origin.absoluteString,
            username: target.username,
            usdzUrlString: target.directUsdzURL?.absoluteString,
            scaleRaw: target.scaleMode.rawValue,
            lastOpenedAt: Date().timeIntervalSince1970
        )
        recentScenes.removeAll { $0.id == entry.id }
        recentScenes.insert(entry, at: 0)
        if recentScenes.count > 8 {
            recentScenes = Array(recentScenes.prefix(8))
        }
        if let data = try? JSONEncoder().encode(recentScenes) {
            UserDefaults.standard.set(data, forKey: recentsDefaultsKey)
        }
    }
}
