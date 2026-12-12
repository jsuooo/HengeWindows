// SPDX-License-Identifier: GPL-2.0-or-later
import SwiftUI
import UIKit
import UniformTypeIdentifiers

/// Exclusive launch screen: the macOS VM and translation layer must not
/// concurrently use the same native JIT cache.
struct WindowsLabView: View {
    @ObservedObject private var jit = JITCoordinator.shared
    @Environment(\.scenePhase) private var scenePhase
    @State private var firmware: URL?
    @State private var disk: URL?
    @State private var firmwareScoped = false
    @State private var diskScoped = false
    @State private var importKind: ImportKind = .firmware
    @State private var picking = false
    @State private var showWindowsDownload = false
    @AppStorage("henge.windows.vcpus") private var vcpus = 4
    @AppStorage("henge.windows.secureBoot") private var secureBoot = true
    @AppStorage("henge.windows.tpm2") private var tpmEnabled = true
    @AppStorage("henge.windows.ramMiB") private var ram = 4096
    @AppStorage("henge.windows.ramMode") private var ramMode = 0
    @AppStorage("henge.windows.displayHz") private var displayHz = 30
    @AppStorage("henge.windows.directx11") private var directx11 = true
    @State private var varsTemplate: URL?
    @State private var varsScoped = false
    @State private var target: URL?
    @AppStorage("henge.windows.diskGiB") private var diskGiB = 64
    @AppStorage("henge.windows.targetName") private var targetName = ""
    @State private var state: Int32 = 0
    @State private var serial = ""
    @State private var input = ""
    @State private var error: String?
    @State private var jitReady = JITBootstrap.ready
    @State private var starting = false
    @State private var startCancelled = false
    @State private var fullScreen = false
    @State private var inputFocusRequest = 0
    @State private var serialEditing = false
    @State private var keyboardStatus = "Waiting for keyboard input"
    @AppStorage("henge.windows.uefiKeyboard") private var consoleKeyboard = true

    private var buildIdentifier: String {
        Bundle.main.object(forInfoDictionaryKey: "HengeBuildCommit") as? String ?? "development"
    }
    private var inputControls: some View {
        VStack(alignment: .leading, spacing: 8) {
            HStack(spacing: 12) {
                Button {
                    serialEditing = false
                    inputFocusRequest += 1
                } label: {
                    Label("Capture input", systemImage: "keyboard")
                        .frame(maxWidth: .infinity)
                }
                Menu {
                    Picker("Keyboard destination", selection: $consoleKeyboard) {
                        Text("UEFI console").tag(true)
                        Text("Windows USB").tag(false)
                    }
                } label: {
                    Label(consoleKeyboard ? "UEFI console" : "Windows USB", systemImage: "arrow.turn.down.right")
                }
                Button { fullScreen.toggle() } label: {
                    Label(fullScreen ? "Exit full screen" : "Full screen",
                          systemImage: fullScreen ? "arrow.down.right.and.arrow.up.left" : "arrow.up.left.and.arrow.down.right")
                        .frame(maxWidth: .infinity)
                }
            }
            .buttonStyle(.borderedProminent)
            .disabled(!busy)
            Text(keyboardStatus).font(.caption.monospaced())
            if consoleKeyboard {
                Text("UEFI console uses your hardware keyboard. Select Windows USB when the Windows installer appears.")
                    .font(.caption).foregroundStyle(.secondary)
            }
        }
        .padding(12)
        .background(.regularMaterial)
    }
    private enum ImportKind { case firmware, disk, vars }
    private var bundledFirmware: URL? { Bundle.main.url(forResource: secureBoot ? "edk2-secure-code" : "edk2-aarch64-code", withExtension: "fd") }
    private var bundledVars: URL? { Bundle.main.url(forResource: secureBoot ? "edk2-secure-vars" : "edk2-arm-vars", withExtension: "fd") }
    private var driverCD: URL? { Bundle.main.url(forResource: "HengeDirectX-ARM64", withExtension: "iso") }
    private var driverCDAttached: Bool { disk != nil && disk == driverCD }
    private var graphicsFrameworks: String { Bundle.main.privateFrameworksPath ?? Bundle.main.bundlePath + "/Frameworks" }
    private var hasDirectXRuntime: Bool {
        ["dxmt-native", "virglrenderer.1", "epoxy.0", "vulkan.1", "EGL", "GLESv2"].allSatisfy {
            FileManager.default.fileExists(atPath: graphicsFrameworks + "/\($0).framework/\($0)")
        }
    }
    private var busy: Bool { starting || state == 1 || state == 3 || state == 4 }
    private var status: String {
        if startCancelled && busy { return "Stopping…" }
        if starting || state == 4 { return "Preparing guest memory…" }
        switch state {
        case 1: return "Running ARM64 firmware"
        case 2: return "Firmware stopped"
        case 3: return "Stopping…"
        default: return "Ready for firmware testing"
        }
    }

    var body: some View {
        NavigationStack {
            ScrollView {
                VStack(alignment: .leading, spacing: 18) {
                    VStack(alignment: .leading, spacing: 10) {
                        Label("HENGE / ARM64", systemImage: "cpu")
                            .font(.caption.weight(.semibold)).foregroundStyle(.cyan)
                        Text("Windows Lab").font(.largeTitle.bold())
                        Text("Build \(buildIdentifier)")
                            .font(.caption.monospaced()).foregroundStyle(.secondary)
                            .textSelection(.enabled)
                        Text("Native ARM64 JIT • Experimental UEFI, ACPI, USB and Metal framebuffer. Windows boot is not yet verified.")
                            .foregroundStyle(.secondary)
                        Label(status, systemImage: busy ? "circle.dotted" : "circle.fill")
                            .foregroundStyle(busy ? .green : .secondary)
                    }
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .padding(20)
                    .background(.thinMaterial, in: RoundedRectangle(cornerRadius: 20))

                    VStack(alignment: .leading, spacing: 12) {
                        Text("Virtual hardware").font(.headline)
                        LabeledContent("Processor", value: "ARM64")
                        Picker("Virtual CPUs", selection: $vcpus) {
                            ForEach([1, 2, 4, 6, 8], id: \.self) { Text("\($0) vCPUs").tag($0) }
                        }
                        Toggle("TPM 2.0 (virtual)", isOn: $tpmEnabled)
                        Toggle("Secure Boot (UEFI)", isOn: $secureBoot).disabled(firmware != nil)
                        Text(firmware == nil ? "Secure Boot uses bundled Microsoft-enrolled UEFI keys. TPM state is saved per system disk. Do not change these settings after enabling BitLocker without a recovery key." : "Custom firmware: Secure Boot policy is controlled by the imported firmware and variables.")
                            .font(.caption).foregroundStyle(.secondary)
                        LabeledContent("Board", value: "GICv3 / PCIe / PL011")
                        Picker("Guest RAM", selection: $ram) {
                            ForEach([128, 256, 512, 1024, 2048, 3072, 4096, 5120, 6144, 8192, 10240, 12288, 16384], id: \.self) {
                                Text("\($0) MiB").tag($0)
                            }
                        }
                        Picker("RAM backing", selection: $ramMode) {
                            Text("Auto (disk on shortage)").tag(0)
                            Text("Physical only").tag(1)
                            Text("Disk-backed").tag(2)
                        }
                        Text("Auto uses storage when guest RAM exceeds available iPad memory. Disk-backed RAM reserves the selected capacity plus 1 GiB free space and writes modified pages in the background. Hot pages stay cached. Changes apply on next boot.")
                            .font(.caption).foregroundStyle(.secondary)
                        LabeledContent("Extended address space", value: Entitlements.extendedAddressing ? "Enabled" : "Not in app signature")
                        if !Entitlements.extendedAddressing {
                            Text("Disk-backed RAM still needs virtual address space. If a large RAM setting fails with errno 12, try 2048 MiB first. Larger mappings may require signing that preserves Extended Virtual Addressing.")
                                .font(.caption).foregroundStyle(.orange)
                        }
                        Toggle("DirectX 11 acceleration (experimental)", isOn: $directx11)
                        if !hasDirectXRuntime {
                            Text("DirectX components are missing from this build. Rebuild with the DirectX runtime, or turn this off to use the firmware display.")
                                .font(.caption).foregroundStyle(.orange)
                        }
                        Text("Install the included Windows ARM64 3D driver and restart Windows. Supports DirectX 10/11 through Metal; DirectX 12 is unavailable on this iOS backend.")
                            .font(.caption).foregroundStyle(.secondary)
                        if let driverCD {
                            Button("Attach DirectX driver CD") { releaseDisk(); disk = driverCD; error = nil }
                                .disabled(target == nil)
                            Text("After installing Windows, attach this CD and boot the system disk. Run Install-DirectX.ps1 from an Administrator PowerShell on the CD, then restart Windows.")
                                .font(.caption).foregroundStyle(.secondary)
                        }
                        Picker("Display frame rate", selection: $displayHz) {
                            ForEach([15, 30, 60], id: \.self) { Text("\($0) fps").tag($0) }
                        }
                        Text("30 fps leaves more CPU time for Windows; 60 fps uses more power. Low Power Mode limits presentation to 30 fps.")
                            .font(.caption).foregroundStyle(.secondary)
                        Divider()
                        fileRow("Firmware", detail: firmware?.lastPathComponent ?? (bundledFirmware == nil ? "UEFI missing" : "Bundled ARM64 UEFI"),
                                choose: { importKind = .firmware; picking = true },
                                clear: firmware == nil ? nil : { releaseFirmware() })
                        fileRow("UEFI vars template (optional)", detail: varsTemplate?.lastPathComponent ?? (firmware == nil ? "Bundled template / saved vars" : "Blank / saved vars"),
                                choose: { importKind = .vars; picking = true },
                                clear: varsTemplate == nil ? nil : { releaseVars() })
                        fileRow("Media disk (read-only)", detail: disk?.lastPathComponent ?? "Not attached",
                                choose: { importKind = .disk; picking = true },
                                clear: disk == nil ? nil : { releaseDisk() })
                        Button { showWindowsDownload = true } label: {
                            Label("Download Windows 11 ARM64", systemImage: "arrow.down.circle.fill")
                        }
                        if let saved = WindowsISODownload.savedISO(), disk != saved {
                            Button("Attach downloaded Windows ISO") {
                                releaseDisk()
                                disk = saved
                                error = nil
                            }
                        }
                        Text("The Windows 11 ARM64 ISO is attached as a USB DVD-ROM. The system disk uses NVMe. Bundled UEFI starts automatically; Windows boot is still experimental.")
                            .font(.caption).foregroundStyle(.secondary)
                        Divider()
                        LabeledContent("System disk", value: target?.lastPathComponent ?? "Not attached")
                        if target == nil {
                            Picker("Capacity", selection: $diskGiB) {
                                ForEach([32, 64, 128], id: \.self) { Text("\($0) GiB").tag($0) }
                            }
                            Button("Create or attach private sparse disk") { createDisk() }
                        } else {
                            Button("Detach system disk") { target = nil; targetName = "" }
                        }
                    }
                    .padding(20)
                    .background(.thinMaterial, in: RoundedRectangle(cornerRadius: 20))
                    .disabled(busy)

                    if let error {
                        Label(error, systemImage: "exclamationmark.triangle").foregroundStyle(.orange)
                    }
                    HStack {
                        if busy {
                            Button(role: .destructive) { startCancelled = true; henge_windows_stop(); refresh() } label: {
                                Label("Stop", systemImage: "stop.fill").frame(maxWidth: .infinity)
                            }.buttonStyle(.borderedProminent).disabled(state == 3)
                        } else if !jitReady {
                            Button { jit.enable() } label: {
                                Label("Enable JIT", systemImage: "bolt.fill").frame(maxWidth: .infinity)
                            }.buttonStyle(.borderedProminent)
                        } else {
                            Button { start() } label: {
                                Label(driverCDAttached ? "Boot Windows with driver CD" : (disk != nil ? "Start Windows installer" : "Boot system disk"),
                                      systemImage: "play.fill").frame(maxWidth: .infinity)
                            }.buttonStyle(.borderedProminent)
                        }
                    }
                    if !busy && jitReady { Button("Run hardware diagnostic") { start(diagnostic: true) } }
                    if busy {
                        VStack(alignment: .leading, spacing: 8) {
                            Label(directx11 ? "DirectX 11 / firmware display" : "Metal firmware display", systemImage: "display")
                                .font(.headline)
                            if !fullScreen {
                                WindowsMetalDisplay(preferredFramesPerSecond: displayHz, focusRequest: inputFocusRequest,
                                                    inputEnabled: !serialEditing, consoleKeyboard: consoleKeyboard,
                                                    onKeyEvent: { keyboardStatus = $0 })
                                    .aspectRatio(16.0 / 9.0, contentMode: .fit)
                                    .clipShape(RoundedRectangle(cornerRadius: 12))
                            }
                            Text("Click the guest display or press Capture input to use your keyboard and mouse. Ctrl+Alt+Esc releases input. Touch: tap to click, two-finger tap for right click, drag to move.")
                                .font(.caption).foregroundStyle(.secondary)
                        }
                    }
                    VStack(alignment: .leading, spacing: 10) {
                        HStack {
                            Label("Serial console", systemImage: "terminal").font(.headline)
                            Spacer()
                            Button("Copy") { UIPasteboard.general.string = serial }.disabled(serial.isEmpty)
                        }
                        ScrollView([.horizontal, .vertical]) {
                            Text(serial.isEmpty ? "No guest output yet." : serial)
                                .font(.system(.caption, design: .monospaced))
                                .foregroundStyle(Color(red: 0.5, green: 0.95, blue: 0.72))
                                .textSelection(.enabled)
                                .frame(maxWidth: .infinity, alignment: .leading)
                                .padding(12)
                        }
                        .frame(minHeight: 180, maxHeight: 320)
                        .background(Color.black, in: RoundedRectangle(cornerRadius: 12))
                        if state == 1 {
                            HStack {
                                TextField("Serial input", text: $input, onEditingChanged: { serialEditing = $0 })
                                    .textFieldStyle(.roundedBorder)
                                    .autocorrectionDisabled().textInputAutocapitalization(.never)
                                    .onSubmit { sendInput() }
                                Button("Send") { sendInput() }
                            }
                        }
                    }
                    Text("Firmware: raw ARM64 reset image, up to 64 MiB. Disk: raw image or USB DVD-ROM ISO. VHDX/QCOW2 are not supported. Use the built-in diagnostic first.")
                        .font(.footnote).foregroundStyle(.secondary)
                }
                .frame(maxWidth: 720)
                .padding(20)
                .frame(maxWidth: .infinity)
            }
            .navigationTitle("Henge Windows")
            .navigationBarTitleDisplayMode(.inline)
        }
        .safeAreaInset(edge: .bottom) { inputControls }
        .fileImporter(isPresented: $picking, allowedContentTypes: [.data]) { result in
            do {
                let url = try result.get()
                let ext = url.pathExtension.lowercased()
                switch importKind {
                case .firmware:
                    guard ["fd", "bin", "rom"].contains(ext) else {
                        error = "Choose an ARM64 .fd, .bin or .rom file."; return
                    }
                    releaseFirmware()
                    firmwareScoped = url.startAccessingSecurityScopedResource()
                    firmware = url
                case .vars:
                    guard ["fd", "bin", "rom"].contains(ext) else {
                        error = "Choose a UEFI vars .fd, .bin or .rom file."; return
                    }
                    releaseVars()
                    varsScoped = url.startAccessingSecurityScopedResource()
                    varsTemplate = url
                case .disk:
                    guard ["raw", "img", "iso"].contains(ext) else {
                        error = "Choose a raw .raw/.img or .iso image."; return
                    }
                    releaseDisk()
                    diskScoped = url.startAccessingSecurityScopedResource()
                    disk = url
                }
                error = nil
            } catch {
                self.error = error.localizedDescription
            }
        }
        .sheet(isPresented: $showWindowsDownload) {
            WindowsISODownload { url in
                releaseDisk()
                disk = url
                error = nil
            }
        }
        .sheet(isPresented: $jit.showSetup) { JITSetupFlow() }
        .fullScreenCover(isPresented: $fullScreen) {
            ZStack {
                Color.black.ignoresSafeArea()
                WindowsMetalDisplay(preferredFramesPerSecond: displayHz, capturePointer: true, focusRequest: inputFocusRequest,
                                    consoleKeyboard: consoleKeyboard, onKeyEvent: { keyboardStatus = $0 })
                    .ignoresSafeArea()
            }
            .safeAreaInset(edge: .bottom) { inputControls }
            .statusBarHidden()
            .persistentSystemOverlays(.hidden)
            .interactiveDismissDisabled()
        }
        .onChange(of: busy) { running in
            if !running { fullScreen = false }
        }
        .task(id: scenePhase) {
            guard scenePhase == .active else {
                if scenePhase == .background { startCancelled = true; henge_windows_stop() }
                return
            }
            jit.enableAtLaunchIfAsked()
            while !Task.isCancelled {
                if !JITBootstrap.prewarmed &&
                    (JITBootstrap.debuggedFlag || JITBootstrap.canGrantOwnJIT) {
                    JITBootstrap.prewarm()
                }
                jitReady = JITBootstrap.ready
                refresh()
                do { try await Task.sleep(nanoseconds: 250_000_000) }
                catch { break }
            }
        }
        .onAppear {
            if target == nil, !targetName.isEmpty, targetName == "System-\(diskGiB)GiB.raw" {
                let root = FileManager.default.urls(for: .documentDirectory, in: .userDomainMask)[0]
                let url = root.appendingPathComponent("WindowsLab").appendingPathComponent(targetName)
                if FileManager.default.fileExists(atPath: url.path) { target = url }
            }
        }
        .onChange(of: jit.attachGeneration) { _ in
            JITBootstrap.prewarm()
            jitReady = JITBootstrap.ready
        }
        .onReceive(NotificationCenter.default.publisher(for: UIApplication.didReceiveMemoryWarningNotification)) { _ in
            henge_windows_memory_pressure()
        }
    }

    private func fileRow(_ name: String, detail: String, choose: @escaping () -> Void,
                         clear: (() -> Void)?) -> some View {
        VStack(alignment: .leading, spacing: 5) {
            Text(name).font(.subheadline.weight(.medium))
            HStack {
                Text(detail).font(.footnote).foregroundStyle(.secondary).lineLimit(1)
                Spacer()
                if let clear { Button("Clear", action: clear).font(.footnote) }
                Button("Choose…", action: choose).font(.footnote)
            }
        }
    }
    private func releaseFirmware() {
        if firmwareScoped { firmware?.stopAccessingSecurityScopedResource() }
        firmwareScoped = false
        firmware = nil
    }
    private func releaseDisk() {
        if diskScoped { disk?.stopAccessingSecurityScopedResource() }
        diskScoped = false
        disk = nil
    }
    private func releaseVars() {
        if varsScoped { varsTemplate?.stopAccessingSecurityScopedResource() }
        varsScoped = false
        varsTemplate = nil
    }
    private func createDisk() {
        do {
            let fm = FileManager.default
            let root = try fm.url(for: .documentDirectory, in: .userDomainMask,
                                  appropriateFor: nil, create: true).appendingPathComponent("WindowsLab", isDirectory: true)
            try fm.createDirectory(at: root, withIntermediateDirectories: true)
            let url = root.appendingPathComponent("System-\(diskGiB)GiB.raw")
            if !fm.fileExists(atPath: url.path) {
                guard fm.createFile(atPath: url.path, contents: nil) else {
                    error = "Cannot create the private system disk."; return
                }
                do {
                    let handle = try FileHandle(forWritingTo: url)
                    defer { try? handle.close() }
                    try handle.truncate(atOffset: UInt64(diskGiB) << 30)
                } catch {
                    try? fm.removeItem(at: url) // Only the new, failed, empty disk.
                    throw error
                }
            }
            let attributes = try fm.attributesOfItem(atPath: url.path)
            guard (attributes[.size] as? NSNumber)?.uint64Value == UInt64(diskGiB) << 30 else {
                error = "A system disk already exists with a different size. It was not changed."; return
            }
            target = url
            targetName = url.lastPathComponent
            error = nil
        } catch {
            self.error = error.localizedDescription
        }
    }
    private func start(diagnostic: Bool = false) {
        error = nil
        if !diagnostic {
            if directx11 && !hasDirectXRuntime { error = "The DirectX runtime is missing. Rebuild the app or turn off DirectX 11 acceleration."; return }
            guard firmware != nil || (bundledFirmware != nil && bundledVars != nil) else {
                error = "ARM64 UEFI files are missing from this build."; return
            }
            if disk != nil && target == nil { createDisk(); if target == nil { return } }
            guard disk != nil || target != nil || firmware != nil else {
                error = "Download or attach a Windows 11 ARM64 ISO, or attach an existing system disk."; return
            }
            if firmware == nil && secureBoot && varsTemplate != nil { error = "Clear the custom UEFI vars template to use bundled Secure Boot keys."; return }
            if vcpus < 2 && disk != nil { error = "Windows 11 requires at least 2 vCPUs."; return }
            if ram < 4096 && disk != nil { error = "Windows 11 requires at least 4096 MiB guest RAM."; return }
        }
        let firmwarePath = diagnostic ? "" : (firmware ?? bundledFirmware)?.path ?? ""
        let diskPath = diagnostic ? "" : disk?.path ?? ""
        let targetPath = diagnostic ? "" : target?.path ?? ""
        let cache = FileManager.default.temporaryDirectory.path
        let varsPath: String
        let tpmPath: String
        do {
            let root = try FileManager.default.url(for: .documentDirectory, in: .userDomainMask,
                appropriateFor: nil, create: true).appendingPathComponent("WindowsLab", isDirectory: true)
            try FileManager.default.createDirectory(at: root, withIntermediateDirectories: true)
            let identity = target?.lastPathComponent ?? "default"
            let varsName = firmware == nil && secureBoot && !diagnostic ? "uefi-secure-\(identity).fd" : (firmware == nil ? "uefi-vars-armvirt-v10.2.fd" : "uefi-vars.fd")
            varsPath = diagnostic ? "" : root.appendingPathComponent(varsName).path
            tpmPath = diagnostic || !tpmEnabled ? "" : root.appendingPathComponent("TPM2-\(identity)", isDirectory: true).path
        } catch {
            self.error = error.localizedDescription
            return
        }
        let template = diagnostic ? "" : (varsTemplate ?? (firmware == nil ? bundledVars : nil))?.path ?? ""
        let selectedRAM = UInt32(ram), selectedMode = Int32(ramMode)
        let selectedCPUs = UInt32(diagnostic ? 1 : vcpus)
        let selectedGraphics: Int32 = !diagnostic && directx11 ? 1 : 0
        let frameworks = graphicsFrameworks
        starting = true
        startCancelled = false
        // Storage reservation and firmware I/O can take time. Keep UIKit and
        // the Stop button responsive while the native board prepares.
        Task {
            let outcome = await Task.detached(priority: .userInitiated) { () -> (Int32, String) in
                if frameworks.withCString({ henge_windows_configure_graphics(selectedGraphics, $0) }) != 0 {
                    return (-1, "Graphics cannot change while a Windows session is active.")
                }
                var message = [CChar](repeating: 0, count: 512)
                let result = firmwarePath.withCString { fp in
                    diskPath.withCString { dp in
                        targetPath.withCString { tp in
                            cache.withCString { cp in
                                varsPath.withCString { vp in
                                    template.withCString { vt in
                                        tpmPath.withCString { tpm in
                                            message.withUnsafeMutableBufferPointer { buf in
                                                henge_windows_start(fp, dp, tp, cp, vp, vt, selectedRAM, selectedMode, selectedCPUs, tpm, buf.baseAddress, buf.count)
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
                return (result, String(cString: message))
            }.value
            starting = false
            if startCancelled || scenePhase != .active { henge_windows_stop() }
            if outcome.0 != 0 && !startCancelled { error = outcome.1 }
            refresh()
        }
    }
    private func sendInput() {
        let data = Array((input + "\r").utf8)
        guard data.count <= 64 else { error = "Serial input is limited to 63 bytes per line."; return }
        let n = data.withUnsafeBytes { bytes in
            henge_windows_serial_input(bytes.baseAddress?.assumingMemoryBound(to: CChar.self), bytes.count)
        }
        if n == data.count { input = ""; error = nil }
        else { error = "The UART accepted only \(n) of \(data.count) bytes; wait for firmware to read them." }
    }
    private func refresh() {
        state = henge_windows_state()
        var buffer = [CChar](repeating: 0, count: 65536)
        _ = buffer.withUnsafeMutableBufferPointer { buf in
            henge_windows_log(buf.baseAddress, buf.count)
        }
        let next = String(cString: buffer)
        if next != serial { serial = next }
    }
}
