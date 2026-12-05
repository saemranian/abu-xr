import SwiftUI
import WebKit

struct AbuXRWebOverlayBridgeView: UIViewRepresentable {
    let url: URL
    let onAttachWebView: (WKWebView) -> Void
    let onCommand: (AbuXRBridgeCommand) -> Void

    func makeCoordinator() -> Coordinator {
        Coordinator(onCommand: onCommand)
    }

    func makeUIView(context: Context) -> WKWebView {
        let controller = WKUserContentController()
        controller.add(context.coordinator, name: "abuXR")
        controller.add(context.coordinator, name: "abuAppClip")

        let config = WKWebViewConfiguration()
        config.userContentController = controller
        config.allowsInlineMediaPlayback = true

        let webView = TransparentPassThroughWebView(frame: .zero, configuration: config)
        webView.isOpaque = false
        webView.backgroundColor = .clear
        webView.scrollView.backgroundColor = .clear
        webView.scrollView.isScrollEnabled = false
        webView.scrollView.bounces = false
        webView.navigationDelegate = context.coordinator
        context.coordinator.onLoadFinished = { [weak webView] in
            if let webView {
                DispatchQueue.main.async {
                    self.onAttachWebView(webView)
                }
            }
        }
        webView.load(URLRequest(url: url))
        return webView
    }

    func updateUIView(_ uiView: WKWebView, context: Context) {
        if uiView.url != url {
            uiView.load(URLRequest(url: url))
        }
    }

    static func dismantleUIView(_ uiView: WKWebView, coordinator: Coordinator) {
        uiView.configuration.userContentController.removeScriptMessageHandler(forName: "abuXR")
        uiView.configuration.userContentController.removeScriptMessageHandler(forName: "abuAppClip")
    }

    final class Coordinator: NSObject, WKScriptMessageHandler, WKNavigationDelegate {
        private let onCommand: (AbuXRBridgeCommand) -> Void
        var onLoadFinished: (() -> Void)?

        init(onCommand: @escaping (AbuXRBridgeCommand) -> Void) {
            self.onCommand = onCommand
        }

        func userContentController(_ userContentController: WKUserContentController, didReceive message: WKScriptMessage) {
            guard message.name == "abuXR" || message.name == "abuAppClip",
                  let body = message.body as? [String: Any],
                  let data = try? JSONSerialization.data(withJSONObject: body),
                  let command = try? JSONDecoder().decode(AbuXRBridgeCommand.self, from: data) else { return }
            DispatchQueue.main.async {
                self.onCommand(command)
            }
        }

        func webView(_ webView: WKWebView, didFinish navigation: WKNavigation!) {
            onLoadFinished?()
        }
    }
}

private final class TransparentPassThroughWebView: WKWebView {
    override func hitTest(_ point: CGPoint, with event: UIEvent?) -> UIView? {
        let hit = super.hitTest(point, with: event)
        return hit === self ? nil : hit
    }
}
