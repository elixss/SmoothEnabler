// SPDX-License-Identifier: GPL-3.0-only

import SwiftUI
import UIKit

/// Scrolls a plain list and times the display link that drives it. The app's
/// Info.plist does not ask for 120 Hz, so stock iOS holds this view to 60.
struct FrameTestView: View {
    @State private var result = FrameResult()
    private let forced = ProcessInfo.processInfo.environment["CA_FORCE_120HZ"] != nil

    var body: some View {
        VStack(spacing: 0) {
            HStack {
                value("\(result.rate)", "Hz")
                value("\(result.late)", "late frames")
                value(String(format: "%.0f ms", result.longest * 1000), "longest gap")
            }
            .padding()
            Text(forced ? "This app was opened with 120 Hz."
                 : "This app was opened without 120 Hz. After activating with Apps on, close it and open it again.")
                .font(.footnote).foregroundStyle(.secondary)
                .multilineTextAlignment(.center).padding([.horizontal, .bottom])
            Scroller(result: $result).ignoresSafeArea(edges: .bottom)
        }
        .navigationTitle("Frame Rate Test").navigationBarTitleDisplayMode(.inline)
    }

    private func value(_ number: String, _ label: String) -> some View {
        VStack {
            Text(number).font(.title.monospacedDigit().bold())
            Text(label).font(.caption).foregroundStyle(.secondary)
        }
        .frame(maxWidth: .infinity).accessibilityElement(children: .combine)
    }
}

struct FrameResult { var rate = 0, late = 0, longest = 0.0 }

private struct Scroller: UIViewRepresentable {
    @Binding var result: FrameResult
    func makeUIView(context: Context) -> ScrollerView { ScrollerView { result = $0 } }
    func updateUIView(_ view: ScrollerView, context: Context) {}
    static func dismantleUIView(_ view: ScrollerView, coordinator: ()) { view.stop() }
}

private final class ScrollerView: UIView {
    private let report: (FrameResult) -> Void
    private let rows = CALayer()
    private var link: CADisplayLink?
    private var result = FrameResult()
    private var last = 0.0, windowStart = 0.0, start = 0.0
    private var frames = 0
    private let rowHeight = 64.0

    init(report: @escaping (FrameResult) -> Void) {
        self.report = report
        super.init(frame: .zero)
        clipsToBounds = true
        layer.addSublayer(rows)
        let link = CADisplayLink(target: self, selector: #selector(tick))
        link.add(to: .main, forMode: .common)
        self.link = link
    }
    required init?(coder: NSCoder) { fatalError() }

    /// The display link retains this view until then.
    func stop() { link?.invalidate(); link = nil }

    override func layoutSubviews() {
        super.layoutSubviews()
        rows.sublayers?.forEach { $0.removeFromSuperlayer() }
        for index in 0...(Int(bounds.height / rowHeight) + 2) {
            let row = CALayer()
            row.frame = CGRect(x: 16, y: Double(index) * rowHeight, width: max(0, bounds.width - 32), height: rowHeight - 10)
            row.cornerRadius = 14
            // Two alternating colors, so moving back two rows is invisible.
            row.backgroundColor = (index.isMultiple(of: 2) ? UIColor.systemTeal : .systemIndigo).cgColor
            rows.addSublayer(row)
        }
    }

    @objc private func tick(_ link: CADisplayLink) {
        let now = link.timestamp
        if start == 0 { start = now; windowStart = now }
        CATransaction.begin(); CATransaction.setDisableActions(true)
        rows.setAffineTransform(CGAffineTransform(translationX: 0,
            y: -((now - start) * 400).truncatingRemainder(dividingBy: rowHeight * 2)))
        CATransaction.commit()
        // The first half second is view setup, not steady motion.
        if last > 0, now - start > 0.5 {
            let gap = now - last
            result.longest = max(result.longest, gap)
            if gap > link.duration * 1.5, gap > 1.5 / Double(max(result.rate, 60)) { result.late += 1 }
        }
        last = now
        frames += 1
        if now - windowStart >= 0.5 {
            result.rate = Int((Double(frames) / (now - windowStart)).rounded())
            frames = 0; windowStart = now
            report(result)
        }
    }
}
