// The installer's window: the game folder (found in Steam, or chosen), what is installed, Install / Update and
// Uninstall, and what was done. The work runs on a background thread; the window only shows it.
using System;
using System.Collections.Generic;
using System.Drawing;
using System.Threading;
using System.Windows.Forms;

namespace FrontLinkSetup
{
    public class SetupForm : Form
    {
        readonly TextBox folder = new TextBox();
        readonly Button browse = new Button(), install = new Button(), uninstall = new Button(), collect = new Button();
        readonly Label state = new Label();
        readonly ProgressBar progress = new ProgressBar();
        readonly TextBox log = new TextBox();
        readonly string zip;
        bool busy;

        public SetupForm(string game, string zipPath)
        {
            zip = zipPath;
            Text = "FrontLink " + BuildInfo.Version + " - multiplayer for Graviteam Tactics: Mius-Front";
            Font = new Font("Segoe UI", 9f);
            ClientSize = new Size(640, 420);
            MinimumSize = new Size(520, 360);
            StartPosition = FormStartPosition.CenterScreen;

            Label l = new Label { Text = "Game folder", AutoSize = true, Location = new Point(12, 15) };
            folder.Location = new Point(100, 12);
            folder.Width = 430;
            folder.Anchor = AnchorStyles.Top | AnchorStyles.Left | AnchorStyles.Right;
            folder.Text = game ?? "";
            folder.TextChanged += delegate { Refresh_(); };
            browse.Text = "Browse...";
            browse.Location = new Point(540, 10);
            browse.Width = 88;
            browse.Anchor = AnchorStyles.Top | AnchorStyles.Right;
            browse.Click += delegate
            {
                using (FolderBrowserDialog d = new FolderBrowserDialog())
                {
                    d.Description = "The game's folder (the one with starter_x64.exe)";
                    if (Directory_(folder.Text)) d.SelectedPath = folder.Text;
                    if (d.ShowDialog(this) == DialogResult.OK) folder.Text = d.SelectedPath;
                }
            };
            state.Location = new Point(12, 46);
            state.Size = new Size(616, 40);
            state.Anchor = AnchorStyles.Top | AnchorStyles.Left | AnchorStyles.Right;
            install.Location = new Point(12, 92);
            install.Size = new Size(150, 32);
            install.Click += delegate
            {
                bool mp = Directory_(folder.Text) && System.IO.File.Exists(System.IO.Path.Combine(folder.Text, Installer.MiusPlayerRecord));
                if (!mp) { Work(false, false); return; }
                if (MessageBox.Show(this, "MiusPlayer is installed in this game, and FrontLink uses the same files.\n\nRemove MiusPlayer and install"
                                    + " FrontLink? MiusPlayer is removed as its own launcher would (the game files it replaced are put back)."
                                    + " To go back later: uninstall FrontLink here, then install MiusPlayer with its launcher.", "FrontLink",
                                    MessageBoxButtons.OKCancel, MessageBoxIcon.Question) == DialogResult.OK)
                    Work(false, true);
            };
            uninstall.Text = "Uninstall";
            uninstall.Location = new Point(172, 92);
            uninstall.Size = new Size(110, 32);
            uninstall.Click += delegate
            {
                if (MessageBox.Show(this, "Remove FrontLink from this game? The game's own files it replaced are put back.", "FrontLink",
                                    MessageBoxButtons.OKCancel, MessageBoxIcon.Question) == DialogResult.OK)
                    Work(true, false);
            };
            collect.Text = "Collect logs";
            collect.Location = new Point(292, 92);
            collect.Size = new Size(110, 32);
            collect.Click += delegate
            {
                // a zip on the desktop for a bug report: nothing is sent anywhere
                try
                {
                    GameInfo g = GameInfo.Read(folder.Text ?? "");
                    if (!g.Exists) { Say("There is no game in this folder."); return; }
                    string to = Support.DefaultZipPath();
                    List<string> put = Support.Collect(g, to);
                    Say("Wrote " + to + " (" + put.Count + " files; passwords and public IP addresses blanked out)."
                        + " Attach it to your bug report.");
                    System.Diagnostics.Process.Start("explorer.exe", "/select,\"" + to + "\"");
                }
                catch (Exception e) { Say("Could not collect the logs: " + e.Message); }
            };
            progress.Location = new Point(412, 98);
            progress.Size = new Size(216, 20);
            progress.Anchor = AnchorStyles.Top | AnchorStyles.Left | AnchorStyles.Right;
            log.Location = new Point(12, 134);
            log.Size = new Size(616, 274);
            log.Anchor = AnchorStyles.Top | AnchorStyles.Bottom | AnchorStyles.Left | AnchorStyles.Right;
            log.Multiline = true;
            log.ReadOnly = true;
            log.ScrollBars = ScrollBars.Vertical;
            Controls.AddRange(new Control[] { l, folder, browse, state, install, uninstall, collect, progress, log });
            Refresh_();
            Say("Privacy: FrontLink connects only to the games you host or join. Problem reports go to other players only when"
                + " they agree, and to a server only if you set one. Once a day the game's menu asks GitHub whether a newer"
                + " FrontLink is out; [update] check = 0 in frontlink\\frontlink.ini turns that off.");
            if (string.IsNullOrEmpty(game)) Say("The game was not found in Steam's libraries: choose its folder.");
        }

        static bool Directory_(string d) { return !string.IsNullOrEmpty(d) && System.IO.Directory.Exists(d); }

        void Say(string line)
        {
            if (InvokeRequired) { BeginInvoke(new Action<string>(Say), line); return; }
            log.AppendText(line + Environment.NewLine);
        }

        void Refresh_()
        {
            GameInfo g = GameInfo.Read(folder.Text ?? "");
            install.Enabled = !busy && g.Exists;
            uninstall.Enabled = !busy && g.Exists && (g.Record != null || g.RecordError != null);
            install.Text = g.Record != null ? "Update" : "Install";
            if (!g.Exists) state.Text = "There is no game in this folder (starter_x64.exe is missing).";
            else if (g.Record != null)
                state.Text = "FrontLink " + g.Record.Version + " is installed. Game: " + g.BuildText()
                           + (g.InstallStale() ? ". The game was updated since: press Update." : ".");
            else state.Text = "FrontLink is not installed. Game: " + g.BuildText() + "."
                            + (System.IO.File.Exists(System.IO.Path.Combine(g.Dir, Installer.MiusPlayerRecord)) ? " MiusPlayer is installed: Install offers to replace it." : "");
        }

        void Work(bool remove, bool switchFromMiusPlayer)
        {
            busy = true;
            Refresh_();
            progress.Value = 0;
            string dir = folder.Text;
            Thread t = new Thread(delegate()
            {
                string done;
                bool ok = false;
                try
                {
                    GameInfo g = GameInfo.Read(dir);
                    Installer.Log say = delegate(string line) { Say(line); };
                    if (remove)
                    {
                        Installer.Uninstall(g, say);
                        done = "FrontLink was removed; the game is as it was.";
                    }
                    else
                    {
                        done = Program.InstallOrUpdate(g, zip, say, delegate(long n, long total)
                        {
                            int pct = total > 0 ? (int)Math.Min(100, n * 100 / total) : 0;
                            BeginInvoke(new Action(delegate { progress.Value = pct; }));
                        }, switchFromMiusPlayer);
                    }
                    ok = true;
                }
                catch (InstallException e) { done = e.Message; }
                catch (ReleaseException e) { done = "The release could not be used: " + e.Message; }
                catch (Exception e) { done = "Failed: " + e.Message; }
                Say(done);
                BeginInvoke(new Action(delegate
                {
                    busy = false;
                    progress.Value = ok ? 100 : 0;
                    Refresh_();
                    MessageBox.Show(this, done, "FrontLink", MessageBoxButtons.OK, ok ? MessageBoxIcon.Information : MessageBoxIcon.Warning);
                }));
            });
            t.IsBackground = true;
            t.Start();
        }
    }
}
