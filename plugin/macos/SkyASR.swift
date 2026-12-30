import AVFoundation
import Speech
import Foundation

@main
struct SkyASR {
    static func main() async throws {
        guard CommandLine.arguments.count >= 2 else { exit(2) }
        let requested = (CommandLine.arguments.count > 2 ? CommandLine.arguments[2] : "zh-HK")
            .replacingOccurrences(of: "-", with: "_")
        guard let locale = await SpeechTranscriber.installedLocales.first(where: { $0.identifier.replacingOccurrences(of: "-", with: "_") == requested }) else { exit(3) }
        let transcriber = SpeechTranscriber(locale: locale, preset: .transcription)
        let file = try AVAudioFile(forReading: URL(fileURLWithPath: CommandLine.arguments[1]))
        let analyzer = SpeechAnalyzer(modules: [transcriber])
        let results = Task {
            var lines = ""
            for try await result in transcriber.results where result.isFinal {
                lines += String(result.text.characters)
            }
            return lines
        }
        if let last = try await analyzer.analyzeSequence(from: file) {
            try await analyzer.finalizeAndFinish(through: last)
        } else {
            await analyzer.cancelAndFinishNow()
        }
        print(try await results.value)
    }
}
