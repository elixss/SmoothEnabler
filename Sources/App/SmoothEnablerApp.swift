// SPDX-License-Identifier: GPL-3.0-only

import SwiftUI

@main struct SmoothEnablerApp: App {
    @StateObject private var model = SmoothModel()
    var body: some Scene {
        WindowGroup { MainView().environmentObject(model) }
    }
}

struct MainView: View {
    @EnvironmentObject private var model: SmoothModel
    @Environment(\.scenePhase) private var phase
    @AppStorage("activateOnOpen") private var activateOnOpen = false
    @State private var triedOnOpen = false

    private var locked: Bool { model.status != .ready || model.applying }
    /// While active, show what is running rather than the choice for next time.
    private var shown: Binding<SmoothSettings> {
        Binding(get: { model.active ?? model.settings }, set: { model.settings = $0 })
    }

    var body: some View {
        NavigationStack {
            Form {
                Section {
                    StatusRow()
                    Button(action: model.activate) {
                        Text(model.applying ? "Activating…" : "Activate")
                            .frame(maxWidth: .infinity).fontWeight(.semibold)
                    }
                    .buttonStyle(.borderedProminent).controlSize(.large)
                    .disabled(locked || !model.settings.changesSomething)
                }

                Section {
                    Toggle("Home Screen", isOn: shown.homeScreen)
                    Toggle("Apps", isOn: shown.apps)
                } header: {
                    Text("120 Hz Motion")
                } footer: {
                    Text("Home Screen includes the App Library and app transitions. Apps covers every app opened after activation. Still screens keep dropping to 10 Hz.")
                }
                .disabled(locked)

                Section {
                    Picker("Camera Control", selection: shown.camera) {
                        ForEach(CameraAction.allCases) { Text($0.title).tag($0.rawValue) }
                    }
                    if model.speedSupported {
                        Stepper(value: shown.speed, in: 1...4, step: 0.25) {
                            LabeledContent("Animation Speed", value: String(format: "%.2f×", shown.wrappedValue.speed))
                        }
                    }
                } header: {
                    Text("Same Activation")
                } footer: {
                    Text("iOS allows one activation per restart, shared with Samae. For Camera Control, choose None in Settings → Camera.")
                }
                .disabled(locked)

                Section {
                    Toggle("Activate When Opened", isOn: $activateOnOpen)
                } footer: {
                    Text("After a restart, opening SmoothEnabler activates your settings right away.")
                }

                Section {
                    NavigationLink("Frame Rate Test") { FrameTestView() }
                    if FileManager.default.fileExists(atPath: model.logURL.path) {
                        ShareLink("Share Log", item: model.logURL)
                    }
                }
            }
            .navigationTitle("SmoothEnabler")
            .overlay { if model.applying { ApplyingView() } }
            .alert("SmoothEnabler", isPresented: Binding(
                get: { model.notice != nil }, set: { if !$0 { model.notice = nil } })) {
                Button("OK") {}
            } message: { Text(model.notice ?? "") }
        }
        .onChange(of: phase, initial: true) {
            guard phase == .active, !model.applying else { return }
            model.refresh()
            let asked = ProcessInfo.processInfo.arguments.contains("--activate")
            if (activateOnOpen || asked) && !triedOnOpen {
                triedOnOpen = true
                model.activate()
            }
        }
    }
}

private struct StatusRow: View {
    @EnvironmentObject private var model: SmoothModel
    var body: some View {
        let (icon, tint, title, detail): (String, Color, String, String) = switch model.status {
        case .active: ("checkmark.circle.fill", .green, "Active", "Until you restart the iPhone.")
        case .ready: ("circle.dashed", .secondary, "Not Active", "Choose your settings, then activate.")
        case .needsRestart: ("arrow.clockwise.circle.fill", .orange, "Restart Required",
            model.otherOwner.map { "\($0) already used this restart's activation." }
                ?? "The last activation did not finish. Restart the iPhone, then try again.")
        case .unsupported: ("xmark.circle.fill", .red, "Not Supported",
            "Needs iPhone 17 Pro Max (24B156) or iPhone Duo (24B91034) with iOS 27.2.1.")
        }
        Label {
            VStack(alignment: .leading, spacing: 2) {
                Text(title).font(.headline)
                Text(detail).font(.subheadline).foregroundStyle(.secondary)
            }
        } icon: {
            Image(systemName: icon).font(.title2).foregroundStyle(tint)
        }
        .accessibilityElement(children: .combine)
        .accessibilityIdentifier("status")
    }
}

private struct ApplyingView: View {
    var body: some View {
        VStack(spacing: 12) {
            ProgressView().controlSize(.large)
            Text("Activating…").font(.headline)
            Text("Keep SmoothEnabler open. This can take a few minutes, and the screen may freeze briefly.")
                .font(.subheadline).foregroundStyle(.secondary).multilineTextAlignment(.center)
        }
        .padding(24).frame(maxWidth: 320)
        .background(.regularMaterial, in: .rect(cornerRadius: 24))
        .frame(maxWidth: .infinity, maxHeight: .infinity)
        .background(.black.opacity(0.35)).ignoresSafeArea()
    }
}
