// FrontLink installer: one exe. It finds the game (Steam), downloads the latest FrontLink release from the repository's
// GitHub Releases (checked against GitHub's SHA-256 and the release's own manifest), backs up any game file it replaces,
// makes the two program files from the player's own game, and records what it did so it can be removed cleanly.
//   FrontLinkSetup.exe                        the window: Install / Update, Uninstall
//   FrontLinkSetup.exe --game <dir> [--zip <FrontLink-X.Y.Z.zip>] (--install | --update | --uninstall | --status) [--switch] [--quiet]
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Windows.Forms;

namespace FrontLinkSetup
{
    public static class Program
    {
        [DllImport("kernel32.dll")] static extern bool AttachConsole(int pid);
        [DllImport("user32.dll")] static extern bool SetProcessDPIAware();

        static bool quiet, switchMp;
        static void Out(string line) { if (!quiet) Console.Out.WriteLine(line); }
        static void Err(string line) { Console.Error.WriteLine(line); }

        [STAThread]
        static int Main(string[] args)
        {
            string game = null, zip = null, action = null;
            for (int i = 0; i < args.Length; i++)
            {
                string a = args[i].ToLowerInvariant();
                if ((a == "--game" || a == "--zip") && i + 1 < args.Length)
                {
                    if (a == "--game") game = args[++i]; else zip = args[++i];
                }
                else if (a == "--install" || a == "--update" || a == "--uninstall" || a == "--status" || a == "--collect-logs")
                {
                    if (action != null && action != a) return Usage("only one of --install, --update, --uninstall, --status, --collect-logs");
                    action = a;
                }
                else if (a == "--quiet") quiet = true;
                else if (a == "--switch") switchMp = true;
                else if (a == "--help" || a == "-h" || a == "/?") return Usage(null);
                else return Usage("unknown argument: " + args[i]);
            }
            if (action == null)
            {
                try { SetProcessDPIAware(); } catch (Exception) { }
                Application.EnableVisualStyles();
                Application.SetCompatibleTextRenderingDefault(false);
                Application.Run(new SetupForm(game ?? Steam.FindGame(), zip));
                return 0;
            }
            AttachConsole(-1);
            if (string.IsNullOrEmpty(game)) game = Steam.FindGame();
            if (string.IsNullOrEmpty(game)) return Usage(action + " needs --game <game folder> (the game was not found in Steam)");
            return Run(game, zip, action);
        }

        static int Usage(string error)
        {
            AttachConsole(-1);
            if (error != null) Err("error: " + error);
            Console.Out.WriteLine("FrontLink installer " + BuildInfo.Version + " (releases of " + BuildInfo.Repo + ")");
            Console.Out.WriteLine("  FrontLinkSetup.exe                      opens the window");
            Console.Out.WriteLine("  FrontLinkSetup.exe [--game <dir>] [--zip <FrontLink-X.Y.Z.zip>] (--install | --update | --uninstall | --status) [--switch] [--quiet]");
            Console.Out.WriteLine("  FrontLinkSetup.exe [--game <dir>] --collect-logs [--zip <out.zip>]   logs, crash dump, settings for a bug report");
            Console.Out.WriteLine("  --switch: MiusPlayer, if installed, is removed first (by its own install record)");
            Console.Out.WriteLine("  exit codes: 0 ok, 1 failed, 2 usage, 3 no game, 4 game running, 5 build not supported, 6 bad release,");
            Console.Out.WriteLine("              7 programs not made, 8 not installed, 10 no release, 11 MiusPlayer installed");
            return error != null ? ExitCodes.Usage : ExitCodes.Ok;
        }

        // The release to install: the --zip, or the repository's latest (null: --update and nothing newer).
        public static ReleasePackage GetPackage(string zip, GameInfo g, bool update, Installer.Log log, GitHub.Progress progress)
        {
            if (zip != null)
                return ReleasePackage.Load(zip);
            log("checking " + GitHub.LatestUrl);
            ReleaseInfo info = GitHub.Latest();
            if (info == null)
                throw new InstallException(ExitCodes.NoRelease, "No release of FrontLink has been published in " + BuildInfo.Repo + " yet.");
            log("latest release: " + info.Version);
            if (update && g.Record != null && Util.CompareVersions(info.Version, g.Record.Version) <= 0 && !g.InstallStale()
                && g.Record.Complete && Installer.AllPresent(g))
                return null;
            log("downloading " + (info.Zip != null ? info.Zip.Name : "?"));
            return GitHub.DownloadPackage(info, progress);
        }

        // install, or update when installed; returns a line for the user
        public static string InstallOrUpdate(GameInfo g, string zip, Installer.Log log, GitHub.Progress progress, bool switchFromMiusPlayer = false)
        {
            Installer.CheckGameFolder(g);
            Installer.CheckNotRunning(g);
            bool installed = g.Record != null;
            ReleasePackage pkg = GetPackage(zip, g, installed, log, progress);
            if (pkg == null)
                return "FrontLink is up to date (" + g.Record.Version + ").";
            if (installed && Installer.Update(g, pkg, log))
                return "FrontLink updated to " + pkg.Manifest.Version + ".";
            if (installed)
                return "FrontLink is up to date (" + g.Record.Version + ").";
            Installer.Install(g, pkg, log, switchFromMiusPlayer);
            return "FrontLink " + pkg.Manifest.Version + " installed. Start the game from Steam; MULTIPLAYER is on the main menu.";
        }

        static int Run(string game, string zip, string action)
        {
            try
            {
                GameInfo g = GameInfo.Read(game);
                if (action == "--collect-logs")
                {
                    string to = zip ?? Support.DefaultZipPath();
                    List<string> put = Support.Collect(g, to);
                    Out("wrote " + to + " (" + put.Count + " files; passwords and public IP addresses blanked out)");
                    foreach (string s in put) Out("  " + s);
                    return ExitCodes.Ok;
                }
                if (action == "--status")
                {
                    Console.Out.WriteLine("game: " + g.Dir);
                    Console.Out.WriteLine("build: " + g.BuildText());
                    Console.Out.WriteLine("installed: " + (g.Record != null ? g.Record.Version + (g.InstallStale() ? " (the game changed since: update)" : "") : "no"));
                    List<RunningProcess> running = Processes.RunningIn(g.Dir, Processes.GameNames);
                    Console.Out.WriteLine("running: " + (running.Count > 0 ? Processes.Describe(running) : "no"));
                    return g.Exists ? ExitCodes.Ok : ExitCodes.NoGame;
                }
                Installer.Log log = delegate(string line) { Out("  " + line); };
                if (action == "--uninstall")
                {
                    Installer.Uninstall(g, log);
                    Out("FrontLink removed from " + g.Dir);
                    return ExitCodes.Ok;
                }
                if (action == "--update" && g.Record == null)
                    throw new InstallException(ExitCodes.NotInstalled, "FrontLink is not installed in this game - install it first.");
                if (action == "--install" && g.Record == null)
                {
                    Installer.CheckGameFolder(g);
                    Installer.CheckNotRunning(g);
                    ReleasePackage pkg = GetPackage(zip, g, false, log, null);
                    Installer.Install(g, pkg, log, switchMp);
                    Out("FrontLink " + pkg.Manifest.Version + " installed in " + g.Dir);
                    return ExitCodes.Ok;
                }
                Out(InstallOrUpdate(g, zip, log, null, switchMp));
                return ExitCodes.Ok;
            }
            catch (InstallException e) { Err("error: " + e.Message); return e.Code; }
            catch (ReleaseException e) { Err("error: " + e.Message); return ExitCodes.BadRelease; }
            catch (Exception e) { Err("error: " + e.Message); return ExitCodes.Failed; }
        }
    }
}
