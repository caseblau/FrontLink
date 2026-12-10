// Installer tests on fake game folders (build_installer.bat builds and runs them): MiusPlayer's removal by its record,
// refusals, and FrontLink's own uninstall.
using System; using System.IO; using System.Text; using FrontLinkSetup;
static class T {
  static int fails = 0;
  static void Check(bool c, string what) { Console.WriteLine((c ? "ok   " : "FAIL ") + what); if (!c) fails++; }
  static void W(string dir, string rel, string text) { string p = Path.Combine(dir, rel); Directory.CreateDirectory(Path.GetDirectoryName(p)); File.WriteAllText(p, text); }
  static string R(string dir, string rel) { string p = Path.Combine(dir, rel); return File.Exists(p) ? File.ReadAllText(p) : null; }
  static string Game(string root, string name, string recName, string backupDir) {
    string g = Path.Combine(root, name); if (Directory.Exists(g)) Directory.Delete(g, true);
    W(g, "starter_x64.exe", "exe"); W(g, "user_save.txt", "mine");
    W(g, "bin/rel/x64/basic_network.codelib", "MOD"); W(g, backupDir + "/bin/rel/x64/basic_network.codelib", "ORIGINAL");
    W(g, "root/programs/mp_join.progpack", "PROG"); W(g, "mod/readme.txt", "R");
    W(g, recName, "{\"mod\":\"MiusPlayer\",\"version\":\"2.8.7\",\"complete\":true,\"files\":[{\"path\":\"bin/rel/x64/basic_network.codelib\"},{\"path\":\"root/programs/mp_join.progpack\"},{\"path\":\"mod/readme.txt\"}],"
      + "\"generated\":[\"root/programs/mp_join.progpack\"],\"created_dirs\":[\"mod\",\"" + backupDir + "\"],\"backups\":[{\"path\":\"bin/rel/x64/basic_network.codelib\",\"backup\":\"" + backupDir + "/bin/rel/x64/basic_network.codelib\"}]}");
    return g;
  }
  static int Main(string[] a) {
    string root = a[0]; Installer.Log log = delegate(string l) { Console.WriteLine("    " + l); };
    string g = Game(root, "mp", "mp_installed.json", "mp_backup");
    Installer.RemoveMiusPlayer(GameInfo.Read(g), log);
    Check(R(g, "bin/rel/x64/basic_network.codelib") == "ORIGINAL", "MiusPlayer: the game's own module is back");
    Check(!File.Exists(Path.Combine(g, "root/programs/mp_join.progpack")) && !Directory.Exists(Path.Combine(g, "mod")), "MiusPlayer: its files and folder are gone");
    Check(!Directory.Exists(Path.Combine(g, "mp_backup")) && !File.Exists(Path.Combine(g, "mp_installed.json")), "MiusPlayer: backup folder and record are gone");
    Check(R(g, "user_save.txt") == "mine" && File.Exists(Path.Combine(g, "starter_x64.exe")), "MiusPlayer: other files untouched");
    // damaged record: refused, nothing touched
    g = Game(root, "bad", "mp_installed.json", "mp_backup"); W(g, "mp_installed.json", "{ not json");
    int code = 0; try { Installer.RemoveMiusPlayer(GameInfo.Read(g), log); } catch (InstallException e) { code = e.Code; Console.WriteLine("    " + e.Message); }
    Check(code == ExitCodes.OtherMod && R(g, "bin/rel/x64/basic_network.codelib") == "MOD", "damaged record: refused, nothing removed");
    // a path out of the folder in the record: refused
    g = Game(root, "evil", "mp_installed.json", "mp_backup"); W(g, "mp_installed.json", "{\"files\":[{\"path\":\"../user_save.txt\"}]}");
    code = 0; try { Installer.RemoveMiusPlayer(GameInfo.Read(g), log); } catch (InstallException e) { code = e.Code; }
    Check(code == ExitCodes.OtherMod && File.Exists(Path.Combine(root, "evil/user_save.txt")), "record pointing outside the folder: refused");
    // the game's build: listed -> installed; unknown (Steam updated the game) -> installed, with a note; known but not
    // listed -> refused
    {
        ReleaseManifest m = new ReleaseManifest(); m.Version = "9.9.9"; m.Builds.Add("public-1");
        GameInfo gi = new GameInfo(); string note;
        gi.Build = new KnownBuild("public-1", "test", 1, 1);
        Check(Installer.BuildAllowed(gi, m, out note) && note == null, "build: a listed build is installed");
        gi.Build = null; gi.ShellStamp = 0x6b19c8eb; gi.MainStamp = 0x6b19c8d2;
        Check(Installer.BuildAllowed(gi, m, out note) && note != null && note.Contains("6b19c8eb"), "build: a newer, unknown build is installed, with a note");
        gi.Build = new KnownBuild("public-0", "test", 2, 2);
        Check(!Installer.BuildAllowed(gi, m, out note), "build: a known build the release leaves out is refused");
    }
    // FrontLink's own uninstall still works after the refactor
    g = Game(root, "fl", "frontlink_installed.json", "frontlink_backup");
    Installer.Uninstall(GameInfo.Read(g), log);
    Check(R(g, "bin/rel/x64/basic_network.codelib") == "ORIGINAL" && !Directory.Exists(Path.Combine(g, "frontlink_backup")) && !File.Exists(Path.Combine(g, "frontlink_installed.json")), "FrontLink uninstall: unchanged");
    // collect logs: the newest logs and settings in a zip, passwords and public addresses blanked, local ones kept
    g = Game(root, "logs", "frontlink_installed.json", "frontlink_backup");
    W(g, "out/frontlink_frontline_100.log", "joined 81.2.69.160:1943 from 192.168.1.20\npassword = hunter2\n");
    W(g, "frontlink/frontlink.ini", "[session]\nrole = host\npassword = hunter2\n");
    W(g, "out/frontlink_crash_x.dmp", "DUMP");
    string z = Path.Combine(root, "logs.zip");
    var put = Support.Collect(GameInfo.Read(g), z);
    string all = "";
    using (var zip = System.IO.Compression.ZipFile.OpenRead(z)) foreach (var e in zip.Entries) using (var r = new StreamReader(e.Open())) all += e.FullName + "\n" + r.ReadToEnd() + "\n";
    Check(put.Count == 4 && all.Contains("summary.txt") && all.Contains("crash/frontlink_crash_x.dmp") && all.Contains("logs/frontlink_frontline_100.log"), "collect logs: log, dump, ini, record and summary in the zip");
    Check(!all.Contains("hunter2") && !all.Contains("81.2.69.160") && all.Contains("x.x.x.160") && all.Contains("192.168.1.20") && all.Contains("role = host"), "collect logs: passwords and public addresses blanked, the rest kept");
    Console.WriteLine(fails == 0 ? "all passed" : fails + " FAILED"); return fails;
  }
}
