import SwiftUI
import WebKit

private enum LiveCompositePreset: String, CaseIterable, Identifiable {
    case ue5 = "UE5"
    case omniverse = "Omniverse"
    case custom = "Custom"

    var id: String { rawValue }

    func defaultURL(host: String) -> String {
        switch self {
        case .ue5: return "http://\(host):80"
        case .omniverse: return "http://\(host):8011/streaming/webrtc-client"
        case .custom: return RigSettings.ueMonitorURL
        }
    }
}

struct UEMonitorView: View {
    @ObservedObject private var clockBridge = AbuClockKitBridge.shared
    @State private var urlString: String = RigSettings.ueMonitorURL
    @State private var preset: LiveCompositePreset = LiveCompositePreset(rawValue: RigSettings.liveCompositePreset) ?? .ue5
    @State private var isControlsExpanded: Bool = true
    @State private var webViewID = UUID()

    var body: some View {
        VStack(spacing: 0) {
            // Minimalist Swiss Header
            HStack(spacing: 10) {
                VStack(alignment: .leading, spacing: 1) {
                    Text("Live Composite")
                        .font(.system(size: 16, weight: .bold))
                        .foregroundColor(ProTheme.textPrimary)
                    Text("UE5 Pixel Streaming & Omniverse RTX")
                        .font(.system(size: 11.5, weight: .medium))
                        .foregroundColor(ProTheme.textSecondary)
                }

                Spacer()

                HStack(spacing: 6) {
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

                Button(action: {
                    withAnimation(.easeInOut(duration: 0.2)) {
                        isControlsExpanded.toggle()
                    }
                }) {
                    Image(systemName: isControlsExpanded ? "chevron.up" : "chevron.down")
                        .font(.system(size: 12, weight: .semibold))
                        .foregroundColor(ProTheme.textPrimary)
                        .frame(width: 32, height: 32)
                        .background(ProTheme.cardBackground, in: Circle())
                        .overlay(Circle().stroke(ProTheme.borderSubtle, lineWidth: 1))
                }

                InfoHelpButton(topic: .ueMonitor)
            }
            .padding(.horizontal, 16)
            .padding(.vertical, 10)
            .background(ProTheme.surface)

            if isControlsExpanded {
                VStack(spacing: 10) {
                    Picker("Engine Preset", selection: $preset) {
                        ForEach(LiveCompositePreset.allCases) { p in
                            Text(p.rawValue).tag(p)
                        }
                    }
                    .pickerStyle(.segmented)
                    .onChange(of: preset) { nextPreset in
                        RigSettings.liveCompositePreset = nextPreset.rawValue
                        if nextPreset != .custom {
                            let host = extractHost(from: urlString) ?? (UserDefaults.standard.string(forKey: "streamIP") ?? "192.168.1.100")
                            urlString = nextPreset.defaultURL(host: host)
                            saveURL()
                        }
                    }

                    HStack(spacing: 8) {
                        TextField("http://<Workstation-IP>:80", text: $urlString, onCommit: {
                            saveURL()
                            webViewID = UUID()
                        })
                        .font(.system(size: 12.5, design: .monospaced))
                        .foregroundColor(ProTheme.textPrimary)
                        .padding(.horizontal, 12)
                        .frame(height: 38)
                        .background(ProTheme.surfaceElevated, in: RoundedRectangle(cornerRadius: 8))
                        .overlay(RoundedRectangle(cornerRadius: 8).stroke(ProTheme.borderSubtle, lineWidth: 1))
                        .autocapitalization(.none)
                        .disableAutocorrection(true)

                        Button(action: {
                            saveURL()
                            webViewID = UUID()
                        }) {
                            Text("Connect")
                                .font(.system(size: 12.5, weight: .bold))
                                .foregroundColor(ProTheme.inkOnAccent)
                                .padding(.horizontal, 14)
                                .frame(height: 38)
                                .background(ProTheme.accent, in: RoundedRectangle(cornerRadius: 8))
                        }
                    }
                }
                .padding(.horizontal, 16)
                .padding(.bottom, 12)
                .background(ProTheme.surface)
                .overlay(
                    Rectangle()
                        .fill(ProTheme.borderSubtle)
                        .frame(height: 1),
                    alignment: .bottom
                )
            }

            ZStack {
                ProTheme.background

                if let url = URL(string: urlString), url.scheme != nil {
                    WebViewContainer(url: url)
                        .id(webViewID)
                } else {
                    VStack(spacing: 8) {
                        Image(systemName: "rectangle.on.rectangle.slash")
                            .font(.system(size: 28))
                            .foregroundColor(ProTheme.textSecondary)
                        Text("Enter a valid UE5 or Omniverse stream URL")
                            .font(.system(size: 13, weight: .medium))
                            .foregroundColor(ProTheme.textSecondary)
                    }
                }
            }
            .frame(maxWidth: .infinity, maxHeight: .infinity)
        }
        .background(ProTheme.background)
    }

    private func saveURL() {
        RigSettings.ueMonitorURL = urlString
    }

    private func extractHost(from raw: String) -> String? {
        URL(string: raw)?.host
    }
}

struct WebViewContainer: UIViewRepresentable {
    let url: URL

    func makeUIView(context: Context) -> WKWebView {
        let config = WKWebViewConfiguration()
        config.allowsInlineMediaPlayback = true
        config.mediaTypesRequiringUserActionForPlayback = []

        let webView = WKWebView(frame: .zero, configuration: config)
        webView.backgroundColor = .black
        webView.scrollView.backgroundColor = .black
        webView.isOpaque = false
        webView.scrollView.bounces = false

        let request = URLRequest(url: url, cachePolicy: .reloadIgnoringLocalAndRemoteCacheData, timeoutInterval: 10)
        webView.load(request)
        return webView
    }

    func updateUIView(_ uiView: WKWebView, context: Context) {}
}
