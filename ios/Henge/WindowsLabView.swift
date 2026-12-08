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
    @State private var ram = 512
    @State private var target: URL?
    @State private var diskGiB = 64
    @State private var state: Int32 = 0
    @State private var serial = ""
    @State private var input = ""
    @State private var error: String?
    @State private var jitReady = JITBootstrap.ready

    private enum ImportKind { case firmware, disk }
    private var busy: Bool { state == 1 || state == 3 }
    private var status: String {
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
                        Text("Experimental native ARM64 firmware board. The Windows installer and desktop are not supported yet.")
                            .foregroundStyle(.secondary)
                        Label(status, systemImage: busy ? "circle.dotted" : "circle.fill")
                            .foregroundStyle(busy ? .green : .secondary)
                    }
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .padding(20)
                    .background(.thinMaterial, in: RoundedRectangle(cornerRadius: 20))

                    VStack(alignment: .leading, spacing: 12) {
                        Text("Virtual hardware").font(.headline)
                        LabeledContent("Processor", value: "ARM64 • 1 vCPU")
                        LabeledContent("Board", value: "GICv3 / PCIe / PL011")
                        Picker("Guest RAM", selection: $ram) {
                            ForEach([128, 256, 512, 1024, 2048, 3072, 4096], id: \.self) {
                                Text("\($0) MiB").tag($0)
                            }
                        }
                        Divider()
                        fileRow("Firmware", detail: firmware?.lastPathComponent ?? "Built-in diagnostic",
                                choose: { importKind = .firmware; picking = true },
                                clear: firmware == nil ? nil : { releaseFirmware() })
                        fileRow("Media disk (read-only)", detail: disk?.lastPathComponent ?? "Not attached",
                                choose: { importKind = .disk; picking = true },
                                clear: disk == nil ? nil : { releaseDisk() })
                        Divider()
                        LabeledContent("System disk", value: target?.lastPathComponent ?? "Not attached")
                        if target == nil {
                            Picker("Capacity", selection: $diskGiB) {
                                ForEach([32, 64, 128], id: \.self) { Text("\($0) GiB").tag($0) }
                            }
                            Button("Create or attach private sparse disk") { createDisk() }
                        } else {
                            Button("Detach system disk") { target = nil }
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
                            Button(role: .destructive) { henge_windows_stop(); refresh() } label: {
                                Label("Stop", systemImage: "stop.fill").frame(maxWidth: .infinity)
                            }.buttonStyle(.borderedProminent).disabled(state == 3)
                        } else if !jitReady {
                            Button { jit.enable() } label: {
                                Label("Enable JIT", systemImage: "bolt.fill").frame(maxWidth: .infinity)
                            }.buttonStyle(.borderedProminent)
                        } else {
                            Button { start() } label: {
                                Label(firmware == nil ? "Run diagnostic" : "Boot firmware",
                                      systemImage: "play.fill").frame(maxWidth: .infinity)
                            }.buttonStyle(.borderedProminent)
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
                                TextField("Serial input", text: $input).textFieldStyle(.roundedBorder)
                                    .autocorrectionDisabled().textInputAutocapitalization(.never)
                                    .onSubmit { sendInput() }
                                Button("Send") { sendInput() }
                            }
                        }
                    }
                    Text("Firmware: raw ARM64 reset image, up to 64 MiB. Disk: sector-aligned raw image, not ISO/VHDX/QCOW2. Use the built-in diagnostic first.")
                        .font(.footnote).foregroundStyle(.secondary)
                }
                .frame(maxWidth: 720)
                .padding(20)
                .frame(maxWidth: .infinity)
            }
            .navigationTitle("Henge Windows")
            .navigationBarTitleDisplayMode(.inline)
        }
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
                case .disk:
                    guard ["raw", "img"].contains(ext) else {
                        error = "Choose a raw .raw or .img disk file."; return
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
        .sheet(isPresented: $jit.showSetup) { JITSetupFlow() }
        .task(id: scenePhase) {
            guard scenePhase == .active else {
                if scenePhase == .background { henge_windows_stop() }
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
        .onChange(of: jit.attachGeneration) { _ in
            JITBootstrap.prewarm()
            jitReady = JITBootstrap.ready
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
            error = nil
        } catch {
            self.error = error.localizedDescription
        }
    }
    private func start() {
        error = nil
        var message = [CChar](repeating: 0, count: 512)
        let firmwarePath = firmware?.path ?? ""
        let diskPath = disk?.path ?? ""
        let targetPath = target?.path ?? ""
        let result = firmwarePath.withCString { fp in
            diskPath.withCString { dp in
                targetPath.withCString { tp in
                    message.withUnsafeMutableBufferPointer { buf in
                        henge_windows_start(fp, dp, tp, UInt32(ram), buf.baseAddress, buf.count)
                    }
                }
            }
        }
        if result != 0 { error = String(cString: message) }
        refresh()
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
