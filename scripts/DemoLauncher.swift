import AppKit
import Foundation

func launch() throws -> Int32 {
    let project = Bundle.main.bundleURL.deletingLastPathComponent()
    let script = project.appendingPathComponent("tests/localhost_sftp.py")
    guard FileManager.default.fileExists(atPath: script.path) else {
        throw NSError(domain: "SyncDesk", code: 1, userInfo: [
            NSLocalizedDescriptionKey: "Помести SyncDesk Demo.app в папку проекта рядом с README.md."
        ])
    }

    let interpreters = [
        project.appendingPathComponent(".venv/bin/python").path,
        "/opt/anaconda3/bin/python",
        "/opt/homebrew/bin/python3",
        "/usr/local/bin/python3",
        "/usr/bin/python3"
    ]
    for python in interpreters where FileManager.default.isExecutableFile(atPath: python) {
        let check = Process()
        check.executableURL = URL(fileURLWithPath: python)
        check.arguments = ["-c", "import asyncssh"]
        check.standardError = FileHandle.nullDevice
        try check.run()
        check.waitUntilExit()
        guard check.terminationStatus == 0 else { continue }

        let demo = Process()
        demo.executableURL = check.executableURL
        demo.currentDirectoryURL = project
        demo.arguments = [script.path, CommandLine.arguments.contains("--test") ? "test" : "demo"]
        try demo.run()
        demo.waitUntilExit()
        return demo.terminationStatus
    }

    throw NSError(domain: "SyncDesk", code: 2, userInfo: [
        NSLocalizedDescriptionKey: "Для демо нужен Python с AsyncSSH. Инструкция по установке есть в README.md."
    ])
}

do {
    let status = try launch()
    if status != 0 {
        throw NSError(domain: "SyncDesk", code: Int(status), userInfo: [
            NSLocalizedDescriptionKey: "Запуск завершился с ошибкой. Проверь наличие dist/SyncDesk.app и .NET 10 Arm64."
        ])
    }
} catch {
    if !CommandLine.arguments.contains("--test") {
        NSApplication.shared.setActivationPolicy(.accessory)
        NSApplication.shared.activate(ignoringOtherApps: true)
        let alert = NSAlert()
        alert.messageText = "Не удалось запустить SyncDesk Demo"
        alert.informativeText = error.localizedDescription
        alert.runModal()
    }
    exit(1)
}
