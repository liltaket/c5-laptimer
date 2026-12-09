// FPVTrackside's protocol file logs one RTC request through its application
// logger. Replace only that unrelated sink, not any encoder/decoder behavior.
namespace Tools
{
    internal static class Logger
    {
        internal enum LogType { Notice }
        internal static readonly Sink TimingLog = new Sink();
        internal sealed class Sink
        {
            internal void Log(object sender, string message, LogType kind) { }
        }
    }
}
