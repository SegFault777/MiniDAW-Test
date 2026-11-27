// MiniDAW for macOS - the arrangement: the timeline with tracks, regions, waveforms and the playhead, drawn with Metal.
// SwiftUI hosts it (NSViewRepresentable); AppKit delivers the events SwiftUI does not (key presses, scroll wheel, magnify gesture, mouse drags).
// NOT BUILT OR TRIED on the machine that wrote it (no Mac).
import SwiftUI
import MetalKit
import simd

struct Quad {
    var rect: SIMD4<Float>    // x, y, width, height in points
    var color: SIMD4<Float>
}

private let shaderSource = """
#include <metal_stdlib>
using namespace metal;
struct Quad { float4 rect; float4 color; };
struct VOut { float4 position [[position]]; float4 color; };
vertex VOut quadVertex(uint vid [[vertex_id]], uint iid [[instance_id]],
                       constant Quad* quads [[buffer(0)]], constant float2& viewport [[buffer(1)]]) {
    const float2 corners[6] = {float2(0, 0), float2(1, 0), float2(0, 1), float2(1, 0), float2(1, 1), float2(0, 1)};
    Quad q = quads[iid];
    float2 p = q.rect.xy + corners[vid] * q.rect.zw;
    VOut o;
    o.position = float4(p.x / viewport.x * 2.0 - 1.0, 1.0 - p.y / viewport.y * 2.0, 0.0, 1.0);
    o.color = q.color;
    return o;
}
fragment float4 quadFragment(VOut in [[stage_in]]) { return in.color; }
"""

struct ArrangementView: NSViewRepresentable {
    @EnvironmentObject var engine: Engine

    func makeCoordinator() -> ArrangementRenderer { ArrangementRenderer() }

    func makeNSView(context: Context) -> ArrangementMTKView {
        let engine = self.engine   // a local constant: the closures below capture it, not the view struct
        let view = ArrangementMTKView()
        let r = context.coordinator
        r.setup(view: view)
        view.delegate = r
        view.renderer = r
        view.isPaused = true
        view.enableSetNeedsDisplay = true
        view.clearColor = MTLClearColor(red: 0.11, green: 0.115, blue: 0.13, alpha: 1)
        view.onTogglePlay = { Task { @MainActor in engine.togglePlay() } }
        view.onSeek = { beats in Task { @MainActor in engine.seek(beats) } }
        view.onSelectTrack = { t in Task { @MainActor in engine.selectedTrack = t } }
        return view
    }

    func updateNSView(_ view: ArrangementMTKView, context: Context) {
        let engine = self.engine
        let r = context.coordinator
        r.tracks = engine.tracks
        r.position = engine.positionBeats
        r.selected = engine.selectedTrack
        r.peaksProvider = { track, region, buckets in engine.peaks(track: track, region: region, buckets: buckets) }
        view.setNeedsDisplay(view.bounds)
    }
}

/// The MTKView with the AppKit event handling.
final class ArrangementMTKView: MTKView {
    var renderer: ArrangementRenderer?
    var onTogglePlay: (() -> Void)?
    var onSeek: ((Double) -> Void)?
    var onSelectTrack: ((Int?) -> Void)?

    override var acceptsFirstResponder: Bool { true }
    override func viewDidMoveToWindow() { window?.makeFirstResponder(self) }

    override func keyDown(with event: NSEvent) {
        if event.charactersIgnoringModifiers == " " { onTogglePlay?() } else { super.keyDown(with: event) }
    }

    override func mouseDown(with event: NSEvent) { click(event) }
    override func mouseDragged(with event: NSEvent) {
        guard let r = renderer else { return }
        let p = convert(event.locationInWindow, from: nil)
        if Float(bounds.height - p.y) < r.rulerHeight { click(event) }   // dragging on the ruler keeps seeking
    }

    private func click(_ event: NSEvent) {
        guard let r = renderer else { return }
        let p = convert(event.locationInWindow, from: nil)
        let x = Float(p.x)
        let y = Float(bounds.height - p.y)   // AppKit's origin is at the bottom left, ours at the top left
        let beat = Double((x + r.scrollX) / r.pixelsPerBeat)
        if y < r.rulerHeight { onSeek?(max(0, beat)); return }
        let lane = Int((y - r.rulerHeight + r.scrollY) / r.laneHeight)
        onSelectTrack?(lane >= 0 && lane < r.tracks.count ? lane : nil)
        setNeedsDisplay(bounds)
    }

    override func scrollWheel(with event: NSEvent) {
        guard let r = renderer else { return }
        if event.modifierFlags.contains(.command) {   // Command + wheel: zoom around the pointer
            r.zoom(by: Float(1 + event.scrollingDeltaY * 0.02), around: Float(convert(event.locationInWindow, from: nil).x))
        } else {
            r.scrollX = max(0, r.scrollX - Float(event.scrollingDeltaX))
            r.scrollY = max(0, r.scrollY - Float(event.scrollingDeltaY))
        }
        setNeedsDisplay(bounds)
    }

    override func magnify(with event: NSEvent) {   // the trackpad pinch
        renderer?.zoom(by: Float(1 + event.magnification), around: Float(convert(event.locationInWindow, from: nil).x))
        setNeedsDisplay(bounds)
    }
}

final class ArrangementRenderer: NSObject, MTKViewDelegate {
    var tracks: [TrackInfo] = []
    var position: Double = 0
    var selected: Int?
    var peaksProvider: ((Int, Int, Int) -> [Float])?
    var pixelsPerBeat: Float = 44
    var scrollX: Float = 0, scrollY: Float = 0
    let rulerHeight: Float = 26, laneHeight: Float = 64

    private var queue: MTLCommandQueue?
    private var pipeline: MTLRenderPipelineState?

    func setup(view: MTKView) {
        guard let device = MTLCreateSystemDefaultDevice() else { return }
        view.device = device
        queue = device.makeCommandQueue()
        guard let library = try? device.makeLibrary(source: shaderSource, options: nil) else { return }
        let d = MTLRenderPipelineDescriptor()
        d.vertexFunction = library.makeFunction(name: "quadVertex")
        d.fragmentFunction = library.makeFunction(name: "quadFragment")
        d.colorAttachments[0].pixelFormat = view.colorPixelFormat
        d.colorAttachments[0].isBlendingEnabled = true
        d.colorAttachments[0].sourceRGBBlendFactor = .sourceAlpha
        d.colorAttachments[0].destinationRGBBlendFactor = .oneMinusSourceAlpha
        d.colorAttachments[0].sourceAlphaBlendFactor = .one
        d.colorAttachments[0].destinationAlphaBlendFactor = .oneMinusSourceAlpha
        pipeline = try? device.makeRenderPipelineState(descriptor: d)
    }

    func zoom(by factor: Float, around x: Float) {
        let beatUnderPointer = (x + scrollX) / pixelsPerBeat
        pixelsPerBeat = min(max(pixelsPerBeat * factor, 6), 400)
        scrollX = max(0, beatUnderPointer * pixelsPerBeat - x)
    }

    private func color(_ type: Int32, muted: Bool) -> SIMD4<Float> {
        let a: Float = muted ? 0.35 : 0.95
        switch type {
        case 0: return SIMD4(0.27, 0.50, 0.92, a)
        case 1: return SIMD4(0.30, 0.68, 0.38, a)
        default: return SIMD4(0.85, 0.65, 0.20, a)
        }
    }

    /// Everything that is on the screen as rectangles.
    private func quads(size: CGSize) -> [Quad] {
        var q: [Quad] = []
        let w = Float(size.width), h = Float(size.height)
        // lanes
        for (i, t) in tracks.enumerated() {
            let y = rulerHeight + Float(i) * laneHeight - scrollY
            if y + laneHeight < rulerHeight || y > h { continue }
            let base: Float = i % 2 == 0 ? 0.135 : 0.155
            q.append(Quad(rect: SIMD4(0, y, w, laneHeight - 1), color: SIMD4(base, base + 0.005, base + 0.02, 1)))
            if selected == t.id { q.append(Quad(rect: SIMD4(0, y, w, laneHeight - 1), color: SIMD4(0.3, 0.5, 1, 0.10))) }
        }
        // beat lines (a stronger one every bar of 4)
        let firstBeat = Int(scrollX / pixelsPerBeat), lastBeat = Int((scrollX + w) / pixelsPerBeat) + 1
        for b in firstBeat...max(firstBeat, lastBeat) {
            let x = Float(b) * pixelsPerBeat - scrollX
            let bar = b % 4 == 0
            q.append(Quad(rect: SIMD4(x, rulerHeight, 1, h), color: SIMD4(1, 1, 1, bar ? 0.10 : 0.04)))
            if bar { q.append(Quad(rect: SIMD4(x, 0, 1, rulerHeight), color: SIMD4(1, 1, 1, 0.35))) }
        }
        // regions and waveforms
        for (i, t) in tracks.enumerated() {
            let y = rulerHeight + Float(i) * laneHeight - scrollY
            for r in t.regions {
                let x = Float(r.start) * pixelsPerBeat - scrollX
                let rw = Float(r.length) * pixelsPerBeat
                if x + rw < 0 || x > w { continue }
                q.append(Quad(rect: SIMD4(x, y + 2, rw, laneHeight - 5), color: color(t.type, muted: r.muted)))
                if !r.isMidi, let provider = peaksProvider {
                    let columns = max(1, min(Int(rw / 2), 4000))
                    let peaks = provider(t.id, r.id, columns)
                    let mid = y + 2 + (laneHeight - 5) / 2, half = (laneHeight - 9) / 2
                    for (c, p) in peaks.enumerated() {
                        let cx = x + Float(c) * rw / Float(columns)
                        if cx + 2 < 0 || cx > w { continue }
                        let ph = max(1, p * half)
                        q.append(Quad(rect: SIMD4(cx, mid - ph, max(1, rw / Float(columns) - 0.2), ph * 2), color: SIMD4(1, 1, 1, 0.55)))
                    }
                }
            }
        }
        // ruler background and the playhead
        q.append(Quad(rect: SIMD4(0, 0, w, rulerHeight), color: SIMD4(0.09, 0.095, 0.105, 0.96)))
        let px = Float(position) * pixelsPerBeat - scrollX
        q.append(Quad(rect: SIMD4(px, 0, 1.5, h), color: SIMD4(1, 0.82, 0.25, 1)))
        return q
    }

    func mtkView(_ view: MTKView, drawableSizeWillChange size: CGSize) {}

    func draw(in view: MTKView) {
        guard let pipeline, let queue, let pass = view.currentRenderPassDescriptor, let drawable = view.currentDrawable,
              let buffer = queue.makeCommandBuffer(), let enc = buffer.makeRenderCommandEncoder(descriptor: pass) else { return }
        let list = quads(size: view.bounds.size)
        enc.setRenderPipelineState(pipeline)
        if !list.isEmpty {
            var viewport = SIMD2<Float>(Float(view.bounds.width), Float(view.bounds.height))
            enc.setVertexBytes(list, length: MemoryLayout<Quad>.stride * list.count, index: 0)
            enc.setVertexBytes(&viewport, length: MemoryLayout<SIMD2<Float>>.stride, index: 1)
            enc.drawPrimitives(type: .triangle, vertexStart: 0, vertexCount: 6, instanceCount: list.count)
        }
        enc.endEncoding()
        buffer.present(drawable)
        buffer.commit()
    }
}
