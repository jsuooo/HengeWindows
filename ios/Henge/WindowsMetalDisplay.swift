// SPDX-License-Identifier: GPL-2.0-or-later
import SwiftUI
import UIKit
import MetalKit

/// Metal accelerates presentation and scaling of the guest's linear UEFI GOP
/// framebuffer. This is not a WDDM/Direct3D virtual GPU or a Metal API bridge.
struct WindowsMetalDisplay: UIViewRepresentable {
    func makeCoordinator() -> Renderer { Renderer() }
    func makeUIView(context: Context) -> InputView {
        let view = InputView(frame: .zero, device: MTLCreateSystemDefaultDevice())
        view.colorPixelFormat = .bgra8Unorm
        view.clearColor = MTLClearColorMake(0, 0, 0, 1)
        view.framebufferOnly = true
        view.preferredFramesPerSecond = 30
        view.enableSetNeedsDisplay = false
        view.isPaused = false
        view.delegate = context.coordinator
        context.coordinator.configure(view)
        view.installInput()
        return view
    }
    func updateUIView(_ view: InputView, context: Context) {}
    static func dismantleUIView(_ view: InputView, coordinator: Renderer) {
        view.isPaused = true
        view.delegate = nil
        view.releaseKeys()
    }

    final class InputView: MTKView {
        private var heldKeys = Set<UInt8>()
        override var canBecomeFirstResponder: Bool { true }
        func installInput() {
            let tap = UITapGestureRecognizer(target: self, action: #selector(handleGuestMouseClick(_:)))
            let right = UITapGestureRecognizer(target: self, action: #selector(handleGuestMouseClick(_:)))
            right.numberOfTouchesRequired = 2
            tap.require(toFail: right)
            let pan = UIPanGestureRecognizer(target: self, action: #selector(handleGuestMousePan(_:)))
            pan.maximumNumberOfTouches = 1
            addGestureRecognizer(tap); addGestureRecognizer(right); addGestureRecognizer(pan)
        }
        @objc private func handleGuestMouseClick(_ gesture: UITapGestureRecognizer) {
            _ = becomeFirstResponder()
            let button: UInt32 = gesture.numberOfTouchesRequired == 2 ? 2 : 1
            henge_windows_mouse(0, 0, button)
            henge_windows_mouse(0, 0, 0)
        }
        @objc private func handleGuestMousePan(_ gesture: UIPanGestureRecognizer) {
            _ = becomeFirstResponder()
            let p = gesture.translation(in: self)
            gesture.setTranslation(.zero, in: self)
            let scale = max(contentScaleFactor, 1)
            henge_windows_mouse(Int32(max(-2048, min(2048, p.x * scale))),
                                Int32(max(-2048, min(2048, p.y * scale))), 0)
        }
        override func pressesBegan(_ presses: Set<UIPress>, with event: UIPressesEvent?) {
            for press in presses {
                if let key = press.key, let usage = UInt8(exactly: key.keyCode.rawValue) {
                    heldKeys.insert(usage); henge_windows_key(usage, 1)
                }
            }
        }
        override func pressesEnded(_ presses: Set<UIPress>, with event: UIPressesEvent?) {
            for press in presses {
                if let key = press.key, let usage = UInt8(exactly: key.keyCode.rawValue) {
                    heldKeys.remove(usage); henge_windows_key(usage, 0)
                }
            }
        }
        override func pressesCancelled(_ presses: Set<UIPress>, with event: UIPressesEvent?) {
            releaseKeys()
        }
        override func didMoveToWindow() {
            super.didMoveToWindow()
            if window == nil { releaseKeys() }
        }
        func releaseKeys() {
            for usage in heldKeys { henge_windows_key(usage, 0) }
            heldKeys.removeAll()
            henge_windows_mouse(0, 0, 0)
        }
    }

    final class Renderer: NSObject, MTKViewDelegate {
        private var queue: MTLCommandQueue?
        private var pipeline: MTLRenderPipelineState?
        private var textures: [MTLTexture?] = [nil, nil, nil]
        private var next = 0
        private let slots = DispatchSemaphore(value: 3)
        private static let shader = """
        #include <metal_stdlib>
        using namespace metal;
        struct Out { float4 position [[position]]; float2 uv; };
        vertex Out boot_vertex(uint id [[vertex_id]], constant float2 &scale [[buffer(0)]]) {
            const float2 pos[6] = { float2(-1,1), float2(-1,-1), float2(1,-1),
                                    float2(-1,1), float2(1,-1), float2(1,1) };
            const float2 uv[6] = { float2(0,0), float2(0,1), float2(1,1),
                                   float2(0,0), float2(1,1), float2(1,0) };
            Out o; o.position = float4(pos[id] * scale, 0, 1); o.uv = uv[id]; return o;
        }
        fragment float4 boot_fragment(Out in [[stage_in]], texture2d<float> screen [[texture(0)]]) {
            constexpr sampler s(coord::normalized, address::clamp_to_edge, filter::linear);
            return float4(screen.sample(s, in.uv).rgb, 1.0);
        }
        """
        func configure(_ view: MTKView) {
            guard let device = view.device else { return }
            queue = device.makeCommandQueue()
            do {
                let lib = try device.makeLibrary(source: Self.shader, options: nil)
                let desc = MTLRenderPipelineDescriptor()
                desc.vertexFunction = lib.makeFunction(name: "boot_vertex")
                desc.fragmentFunction = lib.makeFunction(name: "boot_fragment")
                desc.colorAttachments[0].pixelFormat = view.colorPixelFormat
                pipeline = try device.makeRenderPipelineState(descriptor: desc)
            } catch {
                HengeLog.log("windows-metal", "Pipeline error: \(error)")
            }
        }
        func mtkView(_ view: MTKView, drawableSizeWillChange size: CGSize) {}
        func draw(in view: MTKView) {
            guard let device = view.device, let pipeline, let queue,
                  slots.wait(timeout: .now()) == .success else { return }
            var committed = false
            defer { if !committed { slots.signal() } }
            guard let drawable = view.currentDrawable, let pass = view.currentRenderPassDescriptor,
                  let command = queue.makeCommandBuffer(),
                  let encoder = command.makeRenderCommandEncoder(descriptor: pass) else { return }
            let i = next; next = (next + 1) % textures.count
            var w: UInt32 = 0, h: UInt32 = 0, fourcc: UInt32 = 0
            if let data = henge_windows_frame_copy(&w, &h, &fourcc) {
                defer { henge_windows_free_frame(data) }
                let format: MTLPixelFormat = fourcc == 0x34324258 ? .rgba8Unorm : .bgra8Unorm
                if textures[i]?.width != Int(w) || textures[i]?.height != Int(h) ||
                    textures[i]?.pixelFormat != format {
                    let desc = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: format,
                        width: Int(w), height: Int(h), mipmapped: false)
                    desc.usage = .shaderRead
                    desc.storageMode = .shared
                    textures[i] = device.makeTexture(descriptor: desc)
                }
                if let texture = textures[i] {
                    texture.replace(region: MTLRegionMake2D(0, 0, Int(w), Int(h)), mipmapLevel: 0,
                                    withBytes: data, bytesPerRow: Int(w) * 4)
                    let guestAspect = Float(w) / Float(max(h, 1))
                    let hostAspect = Float(view.drawableSize.width / max(view.drawableSize.height, 1))
                    var scale = SIMD2<Float>(1, 1)
                    if hostAspect > guestAspect { scale.x = guestAspect / hostAspect }
                    else { scale.y = hostAspect / guestAspect }
                    encoder.setRenderPipelineState(pipeline)
                    encoder.setVertexBytes(&scale, length: MemoryLayout<SIMD2<Float>>.stride, index: 0)
                    encoder.setFragmentTexture(texture, index: 0)
                    encoder.drawPrimitives(type: .triangle, vertexStart: 0, vertexCount: 6)
                }
            }
            encoder.endEncoding()
            command.present(drawable)
            let available = slots
            command.addCompletedHandler { _ in available.signal() }
            command.commit(); committed = true
        }
    }
}
