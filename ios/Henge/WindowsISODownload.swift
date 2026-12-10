// SPDX-License-Identifier: GPL-2.0-or-later
import Foundation
import SwiftUI
import UIKit
import WebKit

// Keep the Microsoft download page live: generated ISO URLs expire and must
// never be baked into a release. The final file is private to this app.
@MainActor
private final class WindowsISOTransfer: NSObject, ObservableObject, WKNavigationDelegate, WKUIDelegate, WKDownloadDelegate {
    static let officialPage = URL(string: "https://www.microsoft.com/software-download/windows11arm64")!
    @Published var status = "Choose Windows 11 Arm64 and your preferred language."
    @Published var received: Int64 = 0
    @Published var expected: Int64 = 0
    @Published var active = false
    @Published var result: URL?
    private var download: WKDownload?
    private var partial: URL?
    private var finalURL: URL?

    lazy var browser: WKWebView = {
        let config = WKWebViewConfiguration()
        config.websiteDataStore = .nonPersistent()
        let view = WKWebView(frame: .zero, configuration: config)
        view.navigationDelegate = self
        view.uiDelegate = self
        view.customUserAgent = "Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/17.6 Safari/605.1.15"
        view.load(URLRequest(url: Self.officialPage))
        return view
    }()

    static func directory() throws -> URL {
        let fm = FileManager.default
        let root = try fm.url(for: .documentDirectory, in: .userDomainMask, appropriateFor: nil, create: true)
            .appendingPathComponent("WindowsLab/Downloads", isDirectory: true)
        try fm.createDirectory(at: root, withIntermediateDirectories: true)
        return root
    }
    static func savedISO() -> URL? {
        guard let root = try? directory(),
              let files = try? FileManager.default.contentsOfDirectory(at: root,
                includingPropertiesForKeys: [.contentModificationDateKey], options: [.skipsHiddenFiles]) else { return nil }
        return files.filter { $0.pathExtension.lowercased() == "iso" && $0.lastPathComponent.hasPrefix("Windows11-ARM64-") }
            .sorted {
                let a = (try? $0.resourceValues(forKeys: [.contentModificationDateKey]).contentModificationDate) ?? .distantPast
                let b = (try? $1.resourceValues(forKeys: [.contentModificationDateKey]).contentModificationDate) ?? .distantPast
                return a > b
            }.first
    }

    private static func trusted(_ url: URL?) -> Bool {
        guard let url, url.scheme?.lowercased() == "https",
              url.user == nil, url.password == nil, let host = url.host?.lowercased() else { return false }
        return host == "microsoft.com" || host.hasSuffix(".microsoft.com") ||
            host == "windowsupdate.com" || host.hasSuffix(".windowsupdate.com")
    }
    private static func isoURL(_ url: URL?) -> Bool {
        trusted(url) && url?.pathExtension.lowercased() == "iso"
    }
    func startDirect(_ text: String) {
        guard !active else { return }
        guard let url = URL(string: text.trimmingCharacters(in: .whitespacesAndNewlines)), Self.isoURL(url) else {
            status = "Paste a direct HTTPS .iso link from Microsoft's download page, not the page address."
            return
        }
        active = true
        status = "Connecting to Microsoft…"
        received = 0; expected = 0
        browser.startDownload(using: URLRequest(url: url)) { [weak self] item in
            guard let self else { item.cancel(nil); return }
            self.begin(item)
        }
    }
    private func begin(_ item: WKDownload) {
        if download != nil { item.cancel(nil); return }
        active = true; download = item
        received = 0; expected = 0
        status = "Preparing ISO download…"
        item.delegate = self
    }
    func updateProgress() {
        guard let download else { return }
        received = max(0, download.progress.completedUnitCount)
        if expected <= 0 && download.progress.totalUnitCount > 0 { expected = download.progress.totalUnitCount }
    }
    func cancel() {
        guard let download else { return }
        status = "Cancelling…"
        download.cancel { [weak self] _ in
            self?.reset("Download cancelled.")
        }
    }
    private func reset(_ message: String) {
        if let partial { try? FileManager.default.removeItem(at: partial) }
        partial = nil; finalURL = nil; download = nil; active = false
        status = message
    }
    func webView(_ webView: WKWebView, decidePolicyFor action: WKNavigationAction,
                 decisionHandler: @escaping (WKNavigationActionPolicy) -> Void) {
        if Self.isoURL(action.request.url) || (action.shouldPerformDownload && Self.trusted(action.request.url)) {
            decisionHandler(active ? .cancel : .download)
        } else if action.targetFrame == nil, Self.trusted(action.request.url) {
            decisionHandler(.cancel)
            webView.load(action.request)
        } else { decisionHandler(Self.trusted(action.request.url) ? .allow : .cancel) }
    }
    func webView(_ webView: WKWebView, decidePolicyFor navigationResponse: WKNavigationResponse,
                 decisionHandler: @escaping (WKNavigationResponsePolicy) -> Void) {
        let response = navigationResponse.response
        if Self.trusted(response.url) &&
            (Self.isoURL(response.url) || response.suggestedFilename?.lowercased().hasSuffix(".iso") == true) {
            decisionHandler(active ? .cancel : .download)
        } else { decisionHandler(Self.trusted(response.url) && navigationResponse.canShowMIMEType ? .allow : .cancel) }
    }
    func webView(_ webView: WKWebView, navigationAction: WKNavigationAction, didBecome download: WKDownload) {
        begin(download)
    }
    func webView(_ webView: WKWebView, navigationResponse: WKNavigationResponse, didBecome download: WKDownload) {
        begin(download)
    }
    func webView(_ webView: WKWebView, didFailProvisionalNavigation navigation: WKNavigation!, withError error: Error) {
        if !active && (error as NSError).code != NSURLErrorCancelled {
            status = "Page could not load: \(error.localizedDescription). You can paste a Microsoft ISO link instead."
        }
    }
    func download(_ download: WKDownload, willPerformHTTPRedirection response: HTTPURLResponse,
                  newRequest request: URLRequest, decisionHandler: @escaping (WKDownload.RedirectPolicy) -> Void) {
        decisionHandler(Self.trusted(request.url) ? .allow : .cancel)
    }
    func download(_ download: WKDownload, decideDestinationUsing response: URLResponse,
                  suggestedFilename: String, completionHandler: @escaping (URL?) -> Void) {
        guard self.download === download else { completionHandler(nil); return }
        guard Self.trusted(response.url),
              let http = response as? HTTPURLResponse, http.statusCode == 200,
              suggestedFilename.lowercased().hasSuffix(".iso") || Self.isoURL(response.url) else {
            completionHandler(nil)
            reset("Microsoft did not return an ISO. Generate a fresh download link.")
            return
        }
        let name = suggestedFilename.lowercased()
        guard !name.contains("x64") && !name.contains("amd64") && !name.contains("x86") else {
            completionHandler(nil); reset("Select the Arm64 ISO, not x64/x86."); return
        }
        do {
            let root = try Self.directory()
            let size = response.expectedContentLength
            let free = try root.resourceValues(forKeys: [.volumeAvailableCapacityKey]).volumeAvailableCapacity
            let minimum: Int64 = size > 0 ? size + (1 << 30) : 10 << 30
            if let free, Int64(free) < minimum {
                completionHandler(nil); reset("Not enough free storage for the ISO and 1 GiB reserve."); return
            }
            let base = "Windows11-ARM64-" + UUID().uuidString
            let part = root.appendingPathComponent(base + ".part")
            partial = part
            finalURL = root.appendingPathComponent(base + ".iso")
            expected = max(0, size)
            status = "Downloading Windows 11 Arm64…"
            completionHandler(part)
        } catch {
            completionHandler(nil); reset(error.localizedDescription)
        }
    }
    func downloadDidFinish(_ download: WKDownload) {
        guard self.download === download, let partial, let finalURL else { return }
        do {
            let handle = try FileHandle(forReadingFrom: partial)
            defer { try? handle.close() }
            let size = try handle.seekToEnd()
            // ISO 9660 or UDF volume descriptors; reject HTML/error files.
            var valid = false
            for sector in 16..<32 {
                try handle.seek(toOffset: UInt64(sector * 2048 + 1))
                if let data = try handle.read(upToCount: 5), let signature = String(data: data, encoding: .ascii),
                   ["CD001", "BEA01", "NSR02", "NSR03"].contains(signature) { valid = true; break }
            }
            guard valid, size >= 100 * 1024 * 1024, expected <= 0 || size == UInt64(expected) else {
                reset("Downloaded file is incomplete or is not an ISO."); return
            }
            try FileManager.default.moveItem(at: partial, to: finalURL)
            self.partial = nil
            reset("ISO saved.")
            result = finalURL
        } catch { reset("Cannot save ISO: \(error.localizedDescription)") }
    }
    func download(_ download: WKDownload, didFailWithError error: Error, resumeData: Data?) {
        guard self.download === download else { return }
        reset("Download failed: \(error.localizedDescription). Generate a fresh link and retry.")
    }
}

@MainActor
private struct WindowsISOPage: UIViewRepresentable {
    let transfer: WindowsISOTransfer
    func makeUIView(context: Context) -> WKWebView { transfer.browser }
    func updateUIView(_ uiView: WKWebView, context: Context) {}
}

@MainActor
struct WindowsISODownload: View {
    @Environment(\.dismiss) private var dismiss
    @StateObject private var transfer = WindowsISOTransfer()
    @State private var directURL = ""
    let onAttach: (URL) -> Void

    static func savedISO() -> URL? { WindowsISOTransfer.savedISO() }

    var body: some View {
        NavigationStack {
            VStack(alignment: .leading, spacing: 12) {
                Text("Windows 11 Arm64").font(.title2.bold())
                Text("Choose the Arm64 edition and language on Microsoft's official page. The ISO is saved to this app and attached automatically.")
                    .font(.footnote).foregroundStyle(.secondary)
                Text(transfer.status).font(.callout)
                if transfer.active {
                    if transfer.expected > 0 {
                        ProgressView(value: Double(min(transfer.received, transfer.expected)), total: Double(transfer.expected))
                    } else { ProgressView() }
                    Text(ByteCountFormatter.string(fromByteCount: transfer.received, countStyle: .file))
                        .font(.caption.monospacedDigit())
                    Button("Cancel download", role: .destructive) { transfer.cancel() }
                } else {
                    HStack {
                        TextField("Microsoft direct ISO link (optional)", text: $directURL)
                            .textInputAutocapitalization(.never).autocorrectionDisabled().keyboardType(.URL)
                            .textFieldStyle(.roundedBorder)
                        Button("Download") { transfer.startDirect(directURL) }
                            .disabled(directURL.isEmpty)
                    }
                    Button("Reload Microsoft page") { transfer.browser.load(URLRequest(url: WindowsISOTransfer.officialPage)) }
                        .font(.caption)
                }
                WindowsISOPage(transfer: transfer)
                    .frame(maxWidth: .infinity, maxHeight: .infinity)
                    .clipShape(RoundedRectangle(cornerRadius: 12))
                    .allowsHitTesting(!transfer.active)
            }
            .padding()
            .navigationTitle("Download Windows")
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .cancellationAction) {
                    Button("Close") { dismiss() }.disabled(transfer.active)
                }
            }
        }
        .interactiveDismissDisabled(transfer.active)
        .task {
            while !Task.isCancelled {
                transfer.updateProgress()
                do { try await Task.sleep(nanoseconds: 500_000_000) } catch { break }
            }
        }
        .onChange(of: transfer.result) { result in
            if let result { onAttach(result); dismiss() }
        }
    }
}
