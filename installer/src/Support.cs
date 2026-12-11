// "Collect logs": one zip a player attaches to a bug report, made on his own machine and sent nowhere.
// In it: FrontLink's newest logs, its newest crash dump and the last crash's signature line, frontlink.ini, the install
// record, and a summary (versions, game build, Windows). Passwords and public IP addresses are blanked out first: a
// bug report is often posted in public, and other players' addresses are in a host's log.
using System;
using System.Collections.Generic;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Text;
using System.Text.RegularExpressions;

namespace FrontLinkSetup
{
    public static class Support
    {
        public const int Logs = 6, Dumps = 1;

        // ini lines "password = ..." (and any key naming a secret) keep their key, lose their value
        static readonly Regex SecretLine = new Regex(@"^(\s*[^=;#\r\n]*(password|secret|token|key)[^=\r\n]*=)[^\r\n]*$",
                                                     RegexOptions.IgnoreCase | RegexOptions.Multiline);
        static readonly Regex Ipv4 = new Regex(@"(?<![\d.])(\d{1,3})\.(\d{1,3})\.(\d{1,3})\.(\d{1,3})(?![\d.])");

        public static string Redact(string text)
        {
            text = SecretLine.Replace(text, "$1 (removed)");
            return Ipv4.Replace(text, m =>
            {
                int a, b;
                if (!int.TryParse(m.Groups[1].Value, out a) || !int.TryParse(m.Groups[2].Value, out b) || a > 255 || b > 255) return m.Value;
                // loopback, private and link-local addresses say nothing about anyone: kept, they help with LAN problems
                bool local = a == 127 || a == 10 || (a == 192 && b == 168) || (a == 172 && b >= 16 && b <= 31) || (a == 169 && b == 254)
                             || a == 0;
                return local ? m.Value : "x.x.x." + m.Groups[4].Value;
            });
        }

        static IEnumerable<FileInfo> Newest(string dir, string pattern, int n)
        {
            if (!Directory.Exists(dir)) return new FileInfo[0];
            return new DirectoryInfo(dir).GetFiles(pattern).OrderByDescending(f => f.LastWriteTimeUtc).Take(n);
        }

        static void AddText(ZipArchive zip, string name, string text)
        {
            using (var w = new StreamWriter(zip.CreateEntry(name).Open(), new UTF8Encoding(false))) w.Write(text);
        }

        static string ReadShared(string path)
        {
            // a running game still has its log open for writing
            using (var s = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete))
            using (var r = new StreamReader(s, Encoding.UTF8, true)) return r.ReadToEnd();
        }

        // Writes the zip (its folder must exist); returns what went in, one line each.
        public static List<string> Collect(GameInfo g, string zipPath)
        {
            var put = new List<string>();
            if (File.Exists(zipPath)) File.Delete(zipPath);
            using (var fs = new FileStream(zipPath, FileMode.CreateNew))
            using (var zip = new ZipArchive(fs, ZipArchiveMode.Create))
            {
                var sum = new StringBuilder();
                sum.AppendLine("FrontLink support bundle, made " + DateTime.Now.ToString("yyyy-MM-dd HH:mm") + " by FrontLink Setup " + BuildInfo.Version);
                sum.AppendLine("FrontLink installed: " + (g.Record != null ? g.Record.Version : "no"));
                sum.AppendLine("Game: " + g.BuildText());
                sum.AppendLine("Game stamps: base_shell " + (g.ShellStamp.HasValue ? g.ShellStamp.Value.ToString("x8") : "?")
                               + ", base_main " + (g.MainStamp.HasValue ? g.MainStamp.Value.ToString("x8") : "?"));
                if (g.Steam != null) sum.AppendLine("Steam: " + g.Steam.Describe());
                sum.AppendLine("Windows: " + Environment.OSVersion.VersionString + (Environment.Is64BitOperatingSystem ? ", 64-bit" : ""));
                sum.AppendLine("Passwords and public IP addresses in these files are blanked out.");

                string outDir = Path.Combine(g.Dir, "out");
                foreach (var f in Newest(outDir, "frontlink_*.log", Logs))
                    try { AddText(zip, "logs/" + f.Name, Redact(ReadShared(f.FullName))); put.Add("log " + f.Name); }
                    catch (IOException e) { sum.AppendLine("could not read " + f.Name + ": " + e.Message); }
                foreach (var f in Newest(outDir, "frontlink_crash_*.dmp", Dumps))
                    try { zip.CreateEntryFromFile(f.FullName, "crash/" + f.Name); put.Add("crash dump " + f.Name); }
                    catch (IOException e) { sum.AppendLine("could not read " + f.Name + ": " + e.Message); }
                // the newest problem report (F8 in the game): already cleaned by the games that made it
                foreach (var f in Newest(Path.Combine(outDir, "frontlink_reports"), "frontlink_report_*.zip", 1))
                    try { zip.CreateEntryFromFile(f.FullName, "reports/" + f.Name); put.Add("problem report " + f.Name); }
                    catch (IOException e) { sum.AppendLine("could not read " + f.Name + ": " + e.Message); }
                foreach (string rel in new[] { @"out\frontlink_last_crash.txt", @"out\frontlink_last_crash_reported.txt", @"out\frontlink_crash_streak.txt", @"out\frontlink_crash_streak_used.txt", @"frontlink\frontlink.ini", "frontlink_installed.json" })
                {
                    string p = Path.Combine(g.Dir, rel);
                    if (!File.Exists(p)) continue;
                    try { AddText(zip, rel.Replace('\\', '/'), Redact(ReadShared(p))); put.Add(rel); }
                    catch (IOException e) { sum.AppendLine("could not read " + rel + ": " + e.Message); }
                }
                if (put.Count == 0) sum.AppendLine("No FrontLink logs were found in " + outDir + " - has the game run with FrontLink yet?");
                AddText(zip, "summary.txt", sum.ToString());
            }
            return put;
        }

        public static string DefaultZipPath()
        {
            string desk = Environment.GetFolderPath(Environment.SpecialFolder.DesktopDirectory);
            if (string.IsNullOrEmpty(desk) || !Directory.Exists(desk)) desk = Path.GetTempPath();
            return Path.Combine(desk, "FrontLink-logs-" + DateTime.Now.ToString("yyyyMMdd-HHmm") + ".zip");
        }
    }
}
