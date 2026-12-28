// SPDX-License-Identifier: GPL-3.0-only

import SwiftUI
import UIKit

enum CameraAction: String, CaseIterable, Identifiable {
    case off, flashlight, silentMode
    var id: String { rawValue }
    var title: String {
        switch self {
        case .off: "Off"
        case .flashlight: "Flashlight"
        case .silentMode: "Silent Mode"
        }
    }
}

/// What one run turns on. The saved copy is the user's choice; `active` in the
/// model is what the last successful run of this boot actually applied.
struct SmoothSettings: Codable, Equatable {
    var homeScreen = true
    var apps = true
    var camera = CameraAction.off.rawValue
    var speed = 1.0

    var cameraAction: CameraAction { CameraAction(rawValue: camera) ?? .off }
    var changesSomething: Bool {
        homeScreen || apps || cameraAction != .off || speed != 1
    }
    var options: UInt32 {
        var bits: SmoothOptions = []
        if homeScreen { bits.insert(.homeScreen) }
        if apps { bits.insert(.apps) }
        if cameraAction == .flashlight { bits.insert(.cameraFlashlight) }
        if cameraAction == .silentMode { bits.insert(.cameraSilent) }
        return bits.rawValue
    }
}

@MainActor final class SmoothModel: ObservableObject {
    enum Status { case unsupported, ready, active, needsRestart }

    private struct Applied: Codable { var boot: String; var settings: SmoothSettings }

    @Published var settings: SmoothSettings {
        didSet { Self.save(settings, "settings") }
    }
    @Published private(set) var status = Status.ready
    @Published private(set) var active: SmoothSettings?
    @Published private(set) var otherOwner: String?
    @Published private(set) var applying = false
    @Published var notice: String?

    let speedSupported = smooth_speed_supported()
    let logURL = URL.documentsDirectory.appending(path: "smooth-run.log")

    init() {
        settings = Self.load("settings") ?? SmoothSettings()
        if !speedSupported { settings.speed = 1 }
        refresh()
    }

    func refresh() {
        let applied: Applied? = Self.load("applied")
        active = applied.flatMap { smooth_same_boot($0.boot, smooth_boot_identity()) ? $0.settings : nil }
        otherOwner = smooth_other_owner()
        status = !smooth_supported() ? .unsupported
            : active != nil ? .active
            : smooth_requires_restart() ? .needsRestart : .ready
    }

    func activate() {
        refresh()
        guard status == .ready, !applying, settings.changesSomething else { return }
        let wanted = settings
        applying = true
        let idleTimer = UIApplication.shared.isIdleTimerDisabled
        UIApplication.shared.isIdleTimerDisabled = true
        Task {
            let failure: String? = await Task.detached(priority: .userInitiated) {
                var error: NSString?
                return smooth_apply(wanted.options, 1 / wanted.speed, &error)
                    ? nil : (error as String?) ?? "The change was not confirmed."
            }.value
            UIApplication.shared.isIdleTimerDisabled = idleTimer
            if failure == nil, let boot = smooth_boot_identity() {
                Self.save(Applied(boot: boot, settings: wanted), "applied")
            }
            applying = false
            refresh()
            notice = failure ?? (wanted.apps
                ? "Active until you restart. Close and reopen apps that were already running."
                : "Active until you restart.")
        }
    }

    private static func load<T: Decodable>(_ key: String) -> T? {
        UserDefaults.standard.data(forKey: key).flatMap { try? JSONDecoder().decode(T.self, from: $0) }
    }
    private static func save(_ value: some Encodable, _ key: String) {
        UserDefaults.standard.set(try? JSONEncoder().encode(value), forKey: key)
    }
}
