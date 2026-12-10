// Ported from MiusPlayer's launcher (launcher/src/Installer.cs, 0BSD, VampyrCat) for the FrontLink installer.
// Install / update / uninstall of the mod in one game folder, and the install record <game>\frontlink_installed.json.
//
// Every file the launcher writes is listed in the record with its SHA-256; uninstall removes exactly those,
// puts back any file of the same name that was there before (kept in <game>\frontlink_backup), removes the folders
// the install made when they are empty again, and the record. The two program files are generated here from
// the game's own root\programs.flatdata (see Progpack.cs), never shipped.
using System;
using System.Collections.Generic;
using System.IO;
using System.Text;

namespace FrontLinkSetup
{
    public class InstallException : Exception
    {
        public readonly int Code;
        public InstallException(int code, string message) : base(message) { Code = code; }
    }

    public static class ExitCodes
    {
        public const int Ok = 0;
        public const int Failed = 1;
        public const int Usage = 2;
        public const int NoGame = 3;
        public const int GameRunning = 4;
        public const int BuildNotSupported = 5;
        public const int BadRelease = 6;
        public const int ProgramsFailed = 7;
        public const int NotInstalled = 8;
        public const int PackageEnabled = 9;
        public const int NoRelease = 10;
        public const int OtherMod = 11;
    }

    public class RecordFile
    {
        public string Path;
        public string Sha256;
    }

    public class RecordBackup
    {
        public string Path;      // the game file that was there before the install
        public string Backup;    // where it is kept meanwhile (frontlink_backup/...)
    }

    public class InstallRecord
    {
        public const string FileName = "frontlink_installed.json";

        public string Mod = "FrontLink";
        public string Version;
        public long? Network;
        public string Build;
        public string InstalledUtc;
        public string Launcher;
        public string FlatdataSha256;
        public bool Complete;
        public List<RecordFile> Files = new List<RecordFile>();
        public List<string> Generated = new List<string>();
        public List<string> CreatedDirs = new List<string>();
        public List<RecordBackup> Backups = new List<RecordBackup>();

        public RecordFile FindFile(string rel)
        {
            foreach (RecordFile f in Files)
                if (string.Equals(f.Path, rel, StringComparison.OrdinalIgnoreCase))
                    return f;
            return null;
        }

        public RecordBackup FindBackup(string rel)
        {
            foreach (RecordBackup b in Backups)
                if (string.Equals(b.Path, rel, StringComparison.OrdinalIgnoreCase))
                    return b;
            return null;
        }

        public static InstallRecord Load(string path)
        {
            IDictionary<string, object> d = Json.ParseObject(File.ReadAllText(path, Encoding.UTF8));
            InstallRecord r = new InstallRecord();
            r.Mod = Json.Str(d, "mod");
            r.Version = Json.Str(d, "version");
            r.Network = Json.Num(d, "network");
            r.Build = Json.Str(d, "build");
            r.InstalledUtc = Json.Str(d, "installed_utc");
            r.Launcher = Json.Str(d, "launcher");
            r.FlatdataSha256 = Json.Str(d, "flatdata_sha256");
            bool? c = Json.Bool(d, "complete");
            r.Complete = !c.HasValue || c.Value;
            object[] files = Json.Arr(d, "files");
            if (files == null)
                throw new FormatException("no file list");
            foreach (object o in files)
            {
                IDictionary<string, object> f = o as IDictionary<string, object>;
                string p = f != null ? Json.Str(f, "path") : null;
                if (p == null || Util.SafeRel(p) == null)
                    throw new FormatException("a file path that is not a plain relative path: " + p);
                RecordFile rf = new RecordFile();
                rf.Path = Util.NormRel(p);
                rf.Sha256 = Json.Str(f, "sha256");
                r.Files.Add(rf);
            }
            object[] gen = Json.Arr(d, "generated");
            if (gen != null)
                foreach (object o in gen)
                    if (o is string) r.Generated.Add(Util.NormRel((string)o));
            object[] dirs = Json.Arr(d, "created_dirs");
            if (dirs != null)
                foreach (object o in dirs)
                    if (o is string && Util.SafeRel((string)o) != null) r.CreatedDirs.Add(Util.NormRel((string)o));
            object[] backups = Json.Arr(d, "backups");
            if (backups != null)
                foreach (object o in backups)
                {
                    IDictionary<string, object> b = o as IDictionary<string, object>;
                    if (b == null) continue;
                    RecordBackup rb = new RecordBackup();
                    rb.Path = Json.Str(b, "path");
                    rb.Backup = Json.Str(b, "backup");
                    if (rb.Path == null || rb.Backup == null || Util.SafeRel(rb.Path) == null || Util.SafeRel(rb.Backup) == null)
                        throw new FormatException("a backup entry that is not a plain relative path");
                    rb.Path = Util.NormRel(rb.Path);
                    rb.Backup = Util.NormRel(rb.Backup);
                    r.Backups.Add(rb);
                }
            return r;
        }

        public void Save(string path)
        {
            JObj o = new JObj();
            o.Add("mod", Mod ?? "FrontLink");
            o.Add("version", Version);
            o.Add("network", Network.HasValue ? (object)Network.Value : null);
            o.Add("build", Build);
            o.Add("installed_utc", InstalledUtc);
            o.Add("launcher", Launcher);
            o.Add("flatdata_sha256", FlatdataSha256);
            o.Add("complete", Complete);
            List<object> files = new List<object>();
            foreach (RecordFile f in Files)
                files.Add(new JObj().Add("path", f.Path).Add("sha256", f.Sha256));
            o.Add("files", files);
            o.Add("generated", Generated);
            o.Add("created_dirs", CreatedDirs);
            List<object> backups = new List<object>();
            foreach (RecordBackup b in Backups)
                backups.Add(new JObj().Add("path", b.Path).Add("backup", b.Backup));
            o.Add("backups", backups);
            Util.WriteFileSafe(path, new UTF8Encoding(false).GetBytes(Json.Write(o)));
        }
    }

    public static class Installer
    {
        public const string BackupDir = "frontlink_backup";
        // files an older version of the mod left in the game folder; an install removes them
        public static readonly string[] LegacyLeftovers = { };
        public const string ProgramsDir = "root/programs";

        public delegate void Log(string line);

        public static bool IsReservedPath(string rel)
        {
            string r = Util.NormRel(rel);
            foreach (string n in Progpack.Names)
                if (string.Equals(r, Progpack.RelPathOf(n), StringComparison.OrdinalIgnoreCase))
                    return true;
            return string.Equals(r, InstallRecord.FileName, StringComparison.OrdinalIgnoreCase)
                || r.StartsWith(BackupDir + "/", StringComparison.OrdinalIgnoreCase)
                || string.Equals(r, BackupDir, StringComparison.OrdinalIgnoreCase);
        }

        static string Abs(string game, string rel)
        {
            string s = Util.SafeRel(rel);
            if (s == null)
                throw new InstallException(ExitCodes.Failed, "not a plain relative path: " + rel);
            return Path.Combine(game, s);
        }

        // FrontLink copied in by hand (no record): its files may be replaced and become ours. A basic_network.codelib
        // alone is not taken as ours (it may be MiusPlayer's or another mod's): it is kept in the backup folder.
        public static bool LegacyEvidence(string game)
        {
            return File.Exists(Path.Combine(game, @"frontlink\frontlink.ini")) || File.Exists(Path.Combine(game, @"frontlink\offsets\gtmf.ini"));
        }

        // MiusPlayer, installed by its launcher, uses the same module and program files.
        public const string MiusPlayerRecord = "mp_installed.json";
        public const string UserConfig = "frontlink/frontlink.ini";
        static bool Contains(byte[] hay, byte[] needle)
        {
            for (int i = 0; i + needle.Length <= hay.Length; i++)
            {
                int j = 0;
                while (j < needle.Length && hay[i + j] == needle[j]) j++;
                if (j == needle.Length) return true;
            }
            return false;
        }

        public static void CheckGameFolder(GameInfo g)
        {
            if (!g.Exists)
                throw new InstallException(ExitCodes.NoGame, "There is no game in \"" + g.Dir + "\" (starter_x64.exe is missing).");
        }

        public static void CheckNotRunning(GameInfo g)
        {
            List<RunningProcess> running = Processes.RunningIn(g.Dir, Processes.GameNames);
            if (running.Count > 0)
                throw new InstallException(ExitCodes.GameRunning,
                    "The game is running from this folder (" + Processes.Describe(running) + "). Close it first.");
        }

        // Whether this release goes on this game. A build the release lists: yes. A build this installer does not know at
        // all (Steam updated the game after the release): yes, with a note - the mod checks every one of its code sites
        // against the game when it starts and runs only when they all match (else it stays out, the window title says so,
        // and single player is untouched). A known build the release leaves out: no.
        public static bool BuildAllowed(GameInfo g, ReleaseManifest m, out string note)
        {
            note = null;
            if (m.Supports(g.BuildLabel))
                return true;
            if (g.Build != null)
                return false;
            note = "Your game is a newer build than FrontLink " + m.Version + " was made for (base_shell 0x" + (g.ShellStamp ?? 0).ToString("x8") + ", base_main 0x" + (g.MainStamp ?? 0).ToString("x8") + "). It is installed"
                 + " anyway: when the game starts, FrontLink checks the game's code, and runs only if it all still matches - if not,"
                 + " it stays out of the game (the window title says so) until a newer FrontLink is out.";
            return true;
        }

        public static string NotSupportedText(GameInfo g, ReleaseManifest m)        {
            return "This version of the mod (" + m.Version + ") does not support your game build yet: "
                 + g.BuildText() + ". Supported: " + (m.Builds.Count > 0 ? string.Join(", ", m.Builds.ToArray()) : "none")
                 + ". Wait for a newer version of the mod (or switch the game to a supported Steam branch).";
        }

        class Write
        {
            public string Rel;
            public byte[] Data;
            public bool Generated;
        }

        // switchFromMiusPlayer: MiusPlayer, when installed, is removed first (by its own install record, as its launcher
        // would), once the release is known to suit this game - otherwise its presence stops the install.
        public static void Install(GameInfo g, ReleasePackage pkg, Log log, bool switchFromMiusPlayer = false)
        {
            CheckGameFolder(g);
            CheckNotRunning(g);
            if (g.PackageEnabled != null)
                throw new InstallException(ExitCodes.PackageEnabled,
                    "The multiplayer package in the folder \"" + g.PackageEnabled + "\" is enabled in this game. It uses the same file names: run "
                    + g.PackageEnabled + "\\Disable_Multiplayer.bat first, then install again.");
            bool miusPlayer = File.Exists(Path.Combine(g.Dir, MiusPlayerRecord));
            if (miusPlayer && !switchFromMiusPlayer)
                throw new InstallException(ExitCodes.OtherMod,
                    "MiusPlayer is installed in this game, and FrontLink uses the same files. Let this installer remove it (the window asks;"
                    + " --switch on the command line), or remove it yourself (MiusPlayerLauncher.exe, Uninstall), then install FrontLink.");
            ReleaseManifest m = pkg.Manifest;
            string buildNote;
            if (!BuildAllowed(g, m, out buildNote))
                throw new InstallException(ExitCodes.BuildNotSupported, NotSupportedText(g, m));
            if (buildNote != null)
                log(buildNote);

            string flatPath = Path.Combine(g.Dir, @"root\programs.flatdata");
            if (!File.Exists(flatPath))
                throw new InstallException(ExitCodes.ProgramsFailed, "The game has no root\\programs.flatdata - is the game complete? (Steam: verify the game files.)");
            byte[] flat = File.ReadAllBytes(flatPath);
            List<string> notes = new List<string>();
            List<GeneratedProgram> programs;
            try { programs = Progpack.Generate(flat, notes); }
            catch (AzcfException e)
            {
                throw new InstallException(ExitCodes.ProgramsFailed, "The game's program definitions could not be prepared for multiplayer: " + e.Message);
            }
            foreach (string n in notes)
                log(n);
            if (miusPlayer)
                RemoveMiusPlayer(g, log);

            InstallRecord old = g.Record;
            bool legacy = old == null && (g.LegacyMod || g.RecordError != null);
            if (g.RecordError != null)
                log("frontlink_installed.json was unreadable (" + g.RecordError + "); the mod's files are replaced and a new record written");
            else if (legacy)
                log("an older version of the multiplayer is in the game: it is replaced");

            // the module(s) first, then the other files in the manifest's order, the programs that ask for the
            // module last: a copy that stops half-way leaves a working game
            List<Write> writes = new List<Write>();
            for (int pass = 0; pass < 2; pass++)
                foreach (ManifestFile f in m.Files)
                {
                    bool module = f.Path.EndsWith(".codelib", StringComparison.OrdinalIgnoreCase);
                    if (module != (pass == 0))
                        continue;
                    Write w = new Write();
                    w.Rel = f.Path;
                    w.Data = pkg.Contents[f.Path];
                    writes.Add(w);
                }
            foreach (GeneratedProgram p in programs)
            {
                Write w = new Write();
                w.Rel = p.RelPath;
                w.Data = p.Data;
                w.Generated = true;
                writes.Add(w);
            }

            InstallRecord rec = new InstallRecord();
            rec.Version = m.Version;
            rec.Network = m.Network;
            rec.Build = g.BuildLabel;
            rec.InstalledUtc = DateTime.UtcNow.ToString("yyyy-MM-ddTHH:mm:ssZ");
            rec.Launcher = BuildInfo.Version;
            rec.FlatdataSha256 = Util.Sha256Hex(flat);
            if (old != null)
            {
                rec.CreatedDirs.AddRange(old.CreatedDirs);
                rec.Backups.AddRange(old.Backups);
            }

            string progDir = Path.Combine(g.Dir, @"root\programs");
            if (!Directory.Exists(progDir))
                AddDir(rec, ProgramsDir);
            else if (legacy && OnlyOurPrograms(progDir))
                AddDir(rec, ProgramsDir);

            // the other folders this install makes (frontlink, frontlink/offsets), deepest first so uninstall empties them in order
            List<string> made = new List<string>();
            foreach (Write w in writes)
                for (string d = Path.GetDirectoryName(Util.SafeRel(w.Rel)); !string.IsNullOrEmpty(d); d = Path.GetDirectoryName(d))
                {
                    string rel = Util.NormRel(d);
                    if (!Directory.Exists(Path.Combine(g.Dir, d)) && !made.Contains(rel) && !string.Equals(rel, ProgramsDir, StringComparison.OrdinalIgnoreCase))
                        made.Add(rel);
                }
            made.Sort(delegate(string a, string b) { return b.Split('/').Length.CompareTo(a.Split('/').Length); });
            foreach (string d in made)
                AddDir(rec, d);

            string recPath = Path.Combine(g.Dir, InstallRecord.FileName);
            HashSet<string> newSet = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            foreach (Write w in writes)
                newSet.Add(w.Rel);
            try
            {
                foreach (Write w in writes)
                {
                    string target = Abs(g.Dir, w.Rel);
                    bool ours = legacy || (old != null && old.FindFile(w.Rel) != null);
                    // the player's settings: a frontlink.ini he has changed stays as it is
                    if (string.Equals(w.Rel, UserConfig, StringComparison.OrdinalIgnoreCase) && File.Exists(target))
                    {
                        RecordFile was = old != null ? old.FindFile(w.Rel) : null;
                        string now = Util.Sha256File(target);
                        if (now != Util.Sha256Hex(w.Data) && (was == null || was.Sha256 != now))
                        {
                            RecordFile kept = new RecordFile();
                            kept.Path = w.Rel;
                            kept.Sha256 = now;
                            rec.Files.Add(kept);
                            log("kept your own " + w.Rel + " (the new default is not written over it)");
                            continue;
                        }
                    }
                    if (File.Exists(target) && !ours)
                    {
                        if (string.Equals(w.Rel, "steam_appid.txt", StringComparison.OrdinalIgnoreCase)
                            && File.ReadAllText(target).Trim() == Steam.AppId)
                        {
                            log("kept the game folder's own steam_appid.txt (it already says " + Steam.AppId + ")");
                            continue;
                        }
                        BackUp(g.Dir, rec, w.Rel, log);
                    }
                    Util.WriteFileSafe(target, w.Data);
                    string sha = Util.Sha256File(target);
                    if (sha != Util.Sha256Hex(w.Data))
                        throw new IOException(w.Rel + " did not read back as written");
                    RecordFile rf = new RecordFile();
                    rf.Path = w.Rel;
                    rf.Sha256 = sha;
                    rec.Files.Add(rf);
                    if (w.Generated)
                        rec.Generated.Add(w.Rel);
                    log((w.Generated ? "generated " : "installed ") + w.Rel);
                }
                // files of the version installed before that this one no longer has
                if (old != null)
                    foreach (RecordFile f in old.Files)
                    {
                        if (newSet.Contains(f.Path))
                            continue;
                        Util.DeleteFile(Abs(g.Dir, f.Path));
                        log("removed " + f.Path + " (not part of this version)");
                        RestoreBackup(g.Dir, rec, f.Path, log);
                    }
                foreach (string f in LegacyLeftovers)
                {
                    string p = Path.Combine(g.Dir, f);
                    if (File.Exists(p))
                    {
                        Util.DeleteFile(p);
                        log("removed " + f + " (left by an older version)");
                    }
                }
                rec.Complete = true;
                rec.Save(recPath);
            }
            catch (Exception e)
            {
                if (e is InstallException) throw;
                // keep a record of everything that may be ours now, so Uninstall can still clean up
                if (old != null)
                    foreach (RecordFile f in old.Files)
                        if (rec.FindFile(f.Path) == null && File.Exists(Abs(g.Dir, f.Path)))
                            rec.Files.Add(f);
                rec.Complete = false;
                try { rec.Save(recPath); } catch (Exception) { }
                throw new InstallException(ExitCodes.Failed, "A file could not be written into the game folder: " + e.Message
                    + " The mod may be only partly installed now: install again to complete it, or uninstall to remove it.");
            }
        }

        static void AddDir(InstallRecord rec, string rel)
        {
            foreach (string d in rec.CreatedDirs)
                if (string.Equals(d, rel, StringComparison.OrdinalIgnoreCase))
                    return;
            rec.CreatedDirs.Add(rel);
        }

        static bool OnlyOurPrograms(string dir)
        {
            foreach (string f in Directory.GetFileSystemEntries(dir))
            {
                string n = Path.GetFileName(f);
                bool ours = false;
                foreach (string p in Progpack.Names)
                    if (string.Equals(n, p + ".progpack", StringComparison.OrdinalIgnoreCase)) ours = true;
                if (!ours) return false;
            }
            return true;
        }

        // A file of ours would replace one that is not ours: keep that one in frontlink_backup until uninstall.
        static void BackUp(string game, InstallRecord rec, string rel, Log log)
        {
            if (rec.FindBackup(rel) != null)
            {
                // the original is already kept; this one is a stray copy - replace it
                return;
            }
            string backupRel = BackupDir + "/" + rel;
            string src = Abs(game, rel), dst = Abs(game, backupRel);
            if (!Directory.Exists(Path.Combine(game, BackupDir)))
                AddDir(rec, BackupDir);
            Directory.CreateDirectory(Path.GetDirectoryName(dst));
            Util.DeleteFile(dst);
            File.Move(src, dst);
            RecordBackup b = new RecordBackup();
            b.Path = rel;
            b.Backup = backupRel;
            rec.Backups.Add(b);
            log("the game folder already had its own " + rel + ": kept in " + backupRel + " and put back on uninstall");
        }

        static void RestoreBackup(string game, InstallRecord rec, string rel, Log log)
        {
            RecordBackup b = rec.FindBackup(rel);
            if (b == null)
                return;
            string src = Abs(game, b.Backup), dst = Abs(game, b.Path);
            if (File.Exists(src))
            {
                Util.DeleteFile(dst);
                Directory.CreateDirectory(Path.GetDirectoryName(dst));
                File.Move(src, dst);
                log("put back the game folder's own " + b.Path);
            }
            rec.Backups.Remove(b);
        }

        public static void Uninstall(GameInfo g, Log log)
        {
            CheckGameFolder(g);
            CheckNotRunning(g);
            string recPath = Path.Combine(g.Dir, InstallRecord.FileName);
            if (g.Record == null)
            {
                if (g.RecordError != null)
                    throw new InstallException(ExitCodes.Failed, "frontlink_installed.json in the game folder is damaged (" + g.RecordError
                        + "), so it is not known which files are the mod's. Install again (that writes a new record), then uninstall.");
                if (g.LegacyMod)
                    throw new InstallException(ExitCodes.NotInstalled, "The mod was not installed by this launcher, but an older multiplayer version seems to be"
                        + " in the game. Install (it replaces the old one), then uninstall.");
                throw new InstallException(ExitCodes.NotInstalled, "The mod is not installed in this game.");
            }
            try
            {
                RemoveRecorded(g.Dir, g.Record, BackupDir, log);
                Util.DeleteFile(recPath);
            }
            catch (Exception e)
            {
                if (e is InstallException) throw;
                throw new InstallException(ExitCodes.Failed, "Not everything could be removed: " + e.Message + " Uninstall again once the cause is gone.");
            }
        }

        // MiusPlayer's own uninstall, from its record (mp_installed.json, the same form as ours): its files go, the game
        // files it had kept in mp_backup come back, then the record goes. To go back to MiusPlayer later: uninstall
        // FrontLink, then install MiusPlayer with its launcher.
        public const string MiusPlayerBackupDir = "mp_backup";
        public static void RemoveMiusPlayer(GameInfo g, Log log)
        {
            CheckNotRunning(g);
            string recPath = Path.Combine(g.Dir, MiusPlayerRecord);
            InstallRecord rec;
            try { rec = InstallRecord.Load(recPath); }
            catch (Exception e)
            {
                throw new InstallException(ExitCodes.OtherMod, "MiusPlayer's install record (mp_installed.json) could not be read (" + e.Message
                    + "), so it is not known which files are MiusPlayer's. Remove it with MiusPlayerLauncher.exe, then install FrontLink.");
            }
            log("removing MiusPlayer " + (rec.Version ?? "") + " (it uses the same files)");
            try
            {
                RemoveRecorded(g.Dir, rec, MiusPlayerBackupDir, log);
                Util.DeleteFile(recPath);
            }
            catch (Exception e)
            {
                if (e is InstallException) throw;
                throw new InstallException(ExitCodes.Failed, "MiusPlayer could not be removed completely: " + e.Message
                    + " Remove it with MiusPlayerLauncher.exe, then install FrontLink.");
            }
            log("MiusPlayer removed");
        }

        static void RemoveRecorded(string dir, InstallRecord rec, string backupDir, Log log)
        {
            {
                foreach (RecordFile f in rec.Files)
                {
                    string p = Abs(dir, f.Path);
                    if (!File.Exists(p))
                    {
                        log("already gone: " + f.Path);
                        continue;
                    }
                    bool changed = f.Sha256 != null && Util.Sha256File(p) != f.Sha256;
                    Util.DeleteFile(p);
                    log("removed " + f.Path + (changed ? " (it had been changed since the install)" : ""));
                }
                foreach (RecordBackup b in new List<RecordBackup>(rec.Backups))
                    RestoreBackup(dir, rec, b.Path, log);
                // folders the install made, when nothing else is in them now (the backup folder's own sub-folders too)
                foreach (string d in rec.CreatedDirs)
                {
                    string p = Abs(dir, d);
                    if (!Directory.Exists(p))
                        continue;
                    if (string.Equals(d, backupDir, StringComparison.OrdinalIgnoreCase))
                        RemoveEmptyTree(p);
                    else if (Directory.GetFileSystemEntries(p).Length == 0)
                        Directory.Delete(p);
                    if (!Directory.Exists(p))
                        log("removed the folder " + d + " (empty)");
                }
            }
        }

        static void RemoveEmptyTree(string dir)
        {
            foreach (string sub in Directory.GetDirectories(dir))
                RemoveEmptyTree(sub);
            if (Directory.GetFileSystemEntries(dir).Length == 0)
                Directory.Delete(dir);
        }

        // true when something was done; false = already up to date
        public static bool Update(GameInfo g, ReleasePackage pkg, Log log)
        {
            CheckGameFolder(g);
            if (g.Record == null)
                throw new InstallException(ExitCodes.NotInstalled, "The mod is not installed in this game (nothing to update) - install it first.");
            int cmp = Util.CompareVersions(pkg.Manifest.Version, g.Record.Version);
            if (cmp <= 0 && !g.InstallStale() && g.Record.Complete && AllPresent(g))
                return false;
            if (cmp < 0)
                throw new InstallException(ExitCodes.Failed, "The release (" + pkg.Manifest.Version + ") is older than the installed version ("
                    + g.Record.Version + "); use install to go back to it.");
            if (cmp == 0)
                log(g.InstallStale() ? "the game was updated since the mod was installed: the mod is installed again for it"
                                     : "the installed files are incomplete: the mod is installed again");
            Install(g, pkg, log);
            return true;
        }

        public static bool AllPresent(GameInfo g)
        {
            if (g.Record == null)
                return false;
            foreach (RecordFile f in g.Record.Files)
                if (!File.Exists(Abs(g.Dir, f.Path)))
                    return false;
            return true;
        }
    }
}
