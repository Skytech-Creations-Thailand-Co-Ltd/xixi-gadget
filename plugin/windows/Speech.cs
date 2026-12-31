// Standalone .NET Framework helper. No microphone, shell, network or speech logging.
using System;
using System.IO;
using System.Linq;
using System.Speech.AudioFormat;
using System.Speech.Recognition;
using System.Speech.Synthesis;
using System.Text;
using System.Threading;

internal static class Speech
{
    static readonly UTF8Encoding Utf8 = new UTF8Encoding(false, true);

    static int Recognize(RecognizerInfo recognizer)
    {
        using (var engine = new SpeechRecognitionEngine(recognizer))
        {
            engine.LoadGrammar(new DictationGrammar());
            engine.SetInputToWaveFile("input.wav");
            var text = new StringBuilder();
            // One stream, one EOF. Repeated synchronous Recognize calls can
            // throw after a successful short dictation has exhausted its WAV.
            using (var done = new ManualResetEvent(false))
            {
                bool failed = false;
                engine.SpeechRecognized += delegate(object sender, SpeechRecognizedEventArgs e)
                {
                    if (!String.IsNullOrWhiteSpace(e.Result.Text))
                        text.Append(e.Result.Text.Trim()).Append(' ');
                };
                engine.RecognizeCompleted += delegate(object sender, RecognizeCompletedEventArgs e)
                {
                    failed = e.Cancelled || e.Error != null;
                    done.Set();
                };
                engine.RecognizeAsync(RecognizeMode.Multiple);
                // The parent process enforces the turn deadline, including this wait.
                done.WaitOne();
                if (failed) return 41;
            }
            if (text.Length == 0) return 47;
            File.WriteAllText("transcript.txt", text.ToString().Trim(), Utf8);
            return 0;
        }
    }

    static int Main(string[] args)
    {
        if (args.Length != 1) return 1;
        string action = args[0];
        string culture = Environment.GetEnvironmentVariable("XIXI_CULTURE");
        string name = Environment.GetEnvironmentVariable("XIXI_VOICE");
        try
        {
            var recognizers = SpeechRecognitionEngine.InstalledRecognizers();
            var rec = recognizers.FirstOrDefault(r =>
                String.Equals(r.Culture.Name, culture, StringComparison.OrdinalIgnoreCase));
            if (action == "recognize") return rec == null ? 41 : Recognize(rec);
            using (var synth = new SpeechSynthesizer())
            {
                var voices = synth.GetInstalledVoices().Where(v => v.Enabled).Select(v => v.VoiceInfo);
                var selected = voices.FirstOrDefault(v => String.IsNullOrEmpty(name)
                    ? String.Equals(v.Culture.Name, culture, StringComparison.OrdinalIgnoreCase)
                    : v.Name == name);
                if (action == "list")
                {
                    foreach (var r in recognizers) Console.WriteLine("ASR " + r.Culture.Name);
                    foreach (var v in voices) Console.WriteLine("TTS " + v.Culture.Name + " " + v.Name);
                    return 0;
                }
                if (action == "check")
                {
                    Console.WriteLine("ASR " + (rec == null ? "missing" : rec.Culture.Name));
                    Console.WriteLine("TTS " + (selected == null ? "missing" : selected.Name));
                    return rec == null || selected == null ? 1 : 0;
                }
                if (action != "speak" || selected == null) return 44;
                string reply = File.ReadAllText("reply.txt", Utf8);
                if (String.IsNullOrWhiteSpace(reply)) return 44;
                synth.SelectVoice(selected.Name);
                synth.SetOutputToWaveFile("output.wav", new SpeechAudioFormatInfo(
                    16000, AudioBitsPerSample.Sixteen, AudioChannel.Mono));
                synth.Speak(reply);
                synth.SetOutputToNull();
                return 0;
            }
        }
        catch (Exception)
        {
            return action == "recognize" ? 41 : action == "speak" ? 44 : 1;
        }
    }
}
