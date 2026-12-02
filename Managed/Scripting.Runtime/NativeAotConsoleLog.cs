using System;
using System.IO;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Text;

namespace GameEngine.Scripting.Runtime
{
    /// <summary>
    /// The console of a NativeAOT scripts library. Under CoreCLR, CoreBridge sends Console output to the engine log;
    /// a NativeAOT library has no CoreBridge, so its output would go to the process's standard output, which an
    /// Android app does not have. <see cref="Install"/> sends each console line to the engine log instead
    /// (Console.Error at warning level).
    /// </summary>
    internal sealed class NativeAotConsoleLog : TextWriter
    {
        private const int kInfoLevel = 2;    // GE_Log_Info
        private const int kWarningLevel = 3; // GE_Log_Warn

        private readonly int m_Level;
        private readonly StringBuilder m_Line = new();

        private NativeAotConsoleLog(int level)
        {
            m_Level = level;
        }

        public override Encoding Encoding => Encoding.UTF8;

        /// <summary>Redirects Console.Out and Console.Error to the engine log when this process runs NativeAOT code.</summary>
        internal static void Install()
        {
            if (RuntimeFeature.IsDynamicCodeSupported)
                return;
            Console.SetOut(Synchronized(new NativeAotConsoleLog(kInfoLevel)));
            Console.SetError(Synchronized(new NativeAotConsoleLog(kWarningLevel)));
        }

        public override void Write(char value)
        {
            if (value == '\n')
                Flush();
            else if (value != '\r')
                m_Line.Append(value);
        }

        public override void Flush()
        {
            if (m_Line.Length == 0)
                return;
            string line = m_Line.ToString();
            m_Line.Clear();
            byte[] utf8 = Encoding.UTF8.GetBytes(line);
            unsafe
            {
                fixed (byte* bytes = utf8)
                    _ = GE_Log(m_Level, bytes, (uint)utf8.Length);
            }
        }

        [DllImport("GameEngine.Native", CallingConvention = CallingConvention.Cdecl)]
        private static extern unsafe int GE_Log(int level, byte* message, uint length);
    }
}
