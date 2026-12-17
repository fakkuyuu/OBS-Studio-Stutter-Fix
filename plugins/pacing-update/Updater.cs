// SPDX-License-Identifier: GPL-2.0-or-later
// Built for the .NET Framework already included in Windows 10/11.
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Net;
using System.Reflection;
using System.Security.Cryptography;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading;
using System.Web.Script.Serialization;
using System.Windows.Forms;

static class Updater
{
    const long RepoId = 1496193777;
    const long WorkflowId = 453437600;
    const string Branch = "experiment/game-capture-pacing";
    const string Api = "https://api.github.com/repositories/1496193777/actions/";
    const string Name = "Pacing-33.0.3-x64-QSV";
    const string QsvBuild = "plugins/pacing-update/data/qsv-build.txt";
    const string Build = "plugins/pacing-update/data/build.txt";
    const string HostHash = "800924d5a9300ff6f0de227cd870bbac86790af5e93899d6740928e2013a359b";
    static readonly string[] Files = {
        "bin/64bit/libobs-d3d11.dll",
        "core/win-capture/win-capture.dll",
        "core/win-capture/data/graphics-hook64-pacing.dll",
        "core/win-capture/data/graphics-hook32-pacing.dll",
        "core/win-capture/data/locale/en-US.ini",
        "core/win-capture/data/locale/ja-JP.ini",
        "plugins/pacing-update/pacing-update.dll",
        "PacingUpdate.exe", "disable_updater.txt", Build,
        "core/obs-qsv11/obs-qsv11.dll",
        "core/obs-qsv11/data/locale/en-US.ini",
        "core/obs-qsv11/data/locale/ja-JP.ini", QsvBuild
    };
    static readonly JavaScriptSerializer Json = new JavaScriptSerializer();
    static string Root = Environment.CurrentDirectory;
    static string At(string path) { return Path.Combine(Root, path.Replace('/', Path.DirectorySeparatorChar)); }
    static string State { get { return At("pacing-state"); } }
    static string Obs { get { return At("bin/64bit/obs64.exe"); } }
    static string Me { get { return Assembly.GetExecutingAssembly().Location; } }

    static void Require(bool ok, string message)
    {
        if (!ok) throw new InvalidDataException(message);
    }

    static string Hash(byte[] bytes)
    {
        using (var h = SHA256.Create())
            return BitConverter.ToString(h.ComputeHash(bytes)).Replace("-", "").ToLowerInvariant();
    }

    static bool Portable(string dir)
    {
        return dir != null && File.Exists(Path.Combine(dir, "portable_mode.txt")) &&
               File.Exists(Path.Combine(dir, "bin", "64bit", "obs64.exe"));
    }

    static void VerifyRoot()
    {
#if SELFTEST
        Require(Portable(Root), "Fixture not ready.");
#else
        Require(Portable(Root) && Hash(File.ReadAllBytes(Obs)) == HostHash,
                "OBS 33.0.3 x64 の Pacing ポータブル版を選んでください。");
        if (!File.Exists(At(Build)))
            Require(Hash(File.ReadAllBytes(At(Files[1]))) == "7e5d5d0fec667b06f739b377f889c858f025916b8eaf7bfbfb49cc0e8de9ce97",
                    "対象の R1 / R2 フォルダーを確認してください。");
#endif
    }

    static int Installed() { return File.Exists(At(Build)) ? int.Parse(File.ReadAllText(At(Build)).Trim()) : 0; }

    // R5.11 and older accept only the original ten files. The first update
    // installs this helper. Only that intermediate state can add the same build's QSV files.
    static bool NeedsQsv(int build)
    {
        return build > 0 && build == Installed() && !File.Exists(At(QsvBuild));
    }

    static byte[] Get(string url, int limit, bool asset)
    {
        Uri uri = new Uri(url);
        for (int hop = 0; hop < 7; hop++) {
            Require(uri.Scheme == "https" && uri.IsDefaultPort && uri.UserInfo == "" &&
                    ((!asset && uri.Host == "api.github.com") ||
                     (asset && (uri.Host == "nightly.link" || uri.Host == "github.com" ||
                       uri.Host == "api.github.com" || uri.Host.EndsWith(".githubusercontent.com", StringComparison.Ordinal) ||
                       uri.Host.EndsWith(".blob.core.windows.net", StringComparison.Ordinal)))),
                    "Unexpected download host.");
            var req = (HttpWebRequest)WebRequest.Create(uri);
            req.UserAgent = "Pacing-Update-R3";
            req.AllowAutoRedirect = false;
            req.Timeout = asset ? 90000 : 25000;
            req.ReadWriteTimeout = 60000;
            if (!asset) { req.Accept = "application/vnd.github+json"; req.Headers["X-GitHub-Api-Version"] = "2022-11-28"; }
            using (var res = (HttpWebResponse)req.GetResponse()) {
                if ((int)res.StatusCode >= 300 && (int)res.StatusCode < 400) {
                    uri = new Uri(uri, res.Headers["Location"]);
                    continue;
                }
                Require(res.StatusCode == HttpStatusCode.OK && res.ContentLength <= limit, "Invalid response.");
                using (var src = res.GetResponseStream())
                using (var dst = new MemoryStream()) {
                    byte[] buf = new byte[65536];
                    int n;
                    while ((n = src.Read(buf, 0, buf.Length)) > 0) {
                        Require(dst.Length + n <= limit, "Response too large.");
                        dst.Write(buf, 0, n);
                    }
                    return dst.ToArray();
                }
            }
        }
        throw new IOException("Too many redirects.");
    }

    static object[] Items(string path, string key)
    {
        var value = Json.Deserialize<Dictionary<string,object>>(Encoding.UTF8.GetString(Get(Api + path, 2000000, false)));
        return ((System.Collections.IEnumerable)value[key]).Cast<object>().ToArray();
    }

    static void Print(object info)
    {
        var bytes = Encoding.UTF8.GetBytes(Json.Serialize(info));
        using (var stream = Console.OpenStandardOutput()) stream.Write(bytes, 0, bytes.Length);
    }

    // GitHub's status index can lag behind the run list. Select from the
    // branch's recent pushes and require both completion and success locally.
    static Dictionary<string,object> LatestSuccess(object[] rows)
    {
        return rows.Cast<Dictionary<string,object>>()
            .Where(r => (string)r["status"] == "completed" && (string)r["conclusion"] == "success")
            .OrderByDescending(r => Convert.ToInt32(r["run_number"]))
            .FirstOrDefault();
    }

    static void Check(int requested)
    {
        VerifyRoot();
        int local = Installed();
        const string pushes = "workflows/capture-pacing.yaml/runs?branch=experiment%2Fgame-capture-pacing&event=push";
        var run = LatestSuccess(Items(pushes + "&per_page=20", "workflow_runs"));
        // Keep the old query as a fallback for a long streak of failed builds.
        if (run == null)
            run = LatestSuccess(Items(pushes + "&status=success&per_page=1", "workflow_runs"));
        Require(run != null, "No successful builds.");
        var repo = (Dictionary<string,object>)run["repository"];
        var head = (Dictionary<string,object>)run["head_repository"];
        string fullName = (string)repo["full_name"];
        Require(Convert.ToInt64(repo["id"]) == RepoId && Convert.ToInt64(head["id"]) == RepoId &&
                Convert.ToInt64(run["workflow_id"]) == WorkflowId && (string)run["head_branch"] == Branch &&
                (string)run["event"] == "push" && (string)run["conclusion"] == "success" &&
                (string)run["path"] == ".github/workflows/capture-pacing.yaml" &&
                Regex.IsMatch(fullName, @"^[\w.-]+/[\w.-]+$"), "Invalid build source.");
        int build = Convert.ToInt32(run["run_number"]);
        if (requested == 0) {
            Print(new { build = build, addQsv = NeedsQsv(build), note = (string)run["display_title"] });
            return;
        }
        Require(build == requested && (build > local || NeedsQsv(build)), "Newer build available. Check again.");
        long id = Convert.ToInt64(run["id"]);
        var results = Items("runs/" + id + "/artifacts", "artifacts").Cast<Dictionary<string,object>>();
        var item = results.Single(a => (string)a["name"] == Name && !(bool)a["expired"]);
        var source = (Dictionary<string,object>)item["workflow_run"];
        Require(Convert.ToInt64(source["id"]) == id && (string)source["head_sha"] == (string)run["head_sha"] &&
                Convert.ToInt64(source["head_repository_id"]) == RepoId, "Artifact source mismatch.");
        string sha = (string)item["digest"];
        Require(sha != null && Regex.IsMatch(sha, "^sha256:[0-9a-f]{64}$"), "Missing GitHub checksum.");
        sha = sha.Substring(7);
        var bytes = Get("https://nightly.link/" + fullName + "/actions/runs/" + id + "/" + Name + ".zip", 16000000, true);
        Require(bytes.Length == Convert.ToInt64(item["size_in_bytes"]) && Hash(bytes) == sha, "GitHub SHA-256 mismatch.");
        var files = Unpack(bytes, false);
        Require(Number(files) == build, "Build number mismatch.");
        Directory.CreateDirectory(State);
        File.WriteAllBytes(Path.Combine(State, sha + ".zip"), bytes);
        Print(new { build = build, digest = sha });
    }

    static int Number(Dictionary<string,byte[]> items)
    {
        return items.ContainsKey(Build) ? int.Parse(Encoding.ASCII.GetString(items[Build]).Trim()) : 0;
    }

    static Dictionary<string,byte[]> Unpack(byte[] bytes, bool backup)
    {
        var files = new Dictionary<string,byte[]>();
        using (var zip = new ZipArchive(new MemoryStream(bytes), ZipArchiveMode.Read)) {
            long total = 0;
            foreach (var entry in zip.Entries) {
                string key = entry.FullName.Replace('\\', '/');
                if (key.EndsWith("/") && entry.Length == 0) continue;
                Require(Files.Contains(key) && !files.ContainsKey(key) && entry.Length <= 8000000 &&
                        (total += entry.Length) <= 32000000, "Unexpected file in update.");
                using (var src = entry.Open())
                using (var dst = new MemoryStream()) {
                    src.CopyTo(dst);
                    Require(dst.Length == entry.Length && (dst.Length > 0 || key == "disable_updater.txt"), "Empty file.");
                    files.Add(key, dst.ToArray());
                }
            }
        }
        Require(backup ? Files.Take(6).All(files.ContainsKey) : files.Count == Files.Length, "Incomplete update.");
        if (!backup)
            Require(files[QsvBuild].SequenceEqual(files[Build]), "QSV build mismatch.");
        return files;
    }

    static void Backup(string path)
    {
        using (var file = new FileStream(path, FileMode.CreateNew, FileAccess.Write))
        using (var zip = new ZipArchive(file, ZipArchiveMode.Create)) {
            foreach (string key in Files)
                if (File.Exists(At(key))) zip.CreateEntryFromFile(At(key), key);
        }
    }

    static void ReplaceFiles(Dictionary<string,byte[]> files)
    {
        foreach (var key in Files) {
            string target = At(key);
            // Backups made before QSV was tracked contain no QSV plugin.
            if (!files.ContainsKey(key)) {
                if (!key.StartsWith("core/obs-qsv11/", StringComparison.Ordinal)) File.Delete(target);
                continue;
            }
            byte[] data = files[key];
            bool exists = File.Exists(target);
            if (exists && File.ReadAllBytes(target).SequenceEqual(data)) continue;
            Directory.CreateDirectory(Path.GetDirectoryName(target));
            string tmp = target + "." + Guid.NewGuid().ToString("N") + ".new";
            try {
                File.WriteAllBytes(tmp, data);
                if (exists) File.Replace(tmp, target, null);
                else File.Move(tmp, target);
                Require(File.ReadAllBytes(target).SequenceEqual(data), "Write verification failed.");
            } finally { File.Delete(tmp); }
        }
    }

    static void Install(Dictionary<string,byte[]> files)
    {
        VerifyRoot();
        // Rollback requires the originals of all three QSV files.
        Require(Files.Where(k => k.StartsWith("core/obs-qsv11/", StringComparison.Ordinal))
                     .All(k => File.Exists(At(k))), "Missing original QSV files.");
#if !SELFTEST
        Require(Process.GetProcessesByName("obs64").Length == 0, "OBS をすべて終了してください。");
#endif
        Directory.CreateDirectory(State);
        using (var guard = new FileStream(Path.Combine(State, "lock"), FileMode.OpenOrCreate, FileAccess.ReadWrite, FileShare.None)) {
            string temp = Path.Combine(State, Guid.NewGuid().ToString("N") + ".zip");
            string previous = Path.Combine(State, "previous.zip");
            Backup(temp);
            var old = Unpack(File.ReadAllBytes(temp), true);
            try {
                ReplaceFiles(files);
                if (File.Exists(previous)) File.Replace(temp, previous, null);
                else File.Move(temp, previous);
            } catch {
                ReplaceFiles(old);
                throw;
            }
        }
    }

    static void Restart()
    {
        Process.Start(new ProcessStartInfo(Obs, "--portable") { WorkingDirectory = Path.GetDirectoryName(Obs), UseShellExecute = true });
    }

    static void Apply(string[] args)
    {
        string marker = Me + ".approved";
        int pid = int.Parse(args[1]);
        Process parent = null;
        try { parent = Process.GetProcessById(pid); } catch (ArgumentException) {}
        if (parent != null) {
            try {
                if (!parent.HasExited) {
                    Require(String.Equals(parent.MainModule.FileName, Obs, StringComparison.OrdinalIgnoreCase), "Unexpected OBS process.");
                    Require(parent.WaitForExit(90000), "OBS が終了しなかったため、更新を中止しました。");
                }
            } catch (InvalidOperationException) { if (!parent.HasExited) throw; }
        }
        for (int i = 0; i < 50 && !File.Exists(marker); i++) Thread.Sleep(100);
        if (!File.Exists(marker)) return;
        File.Delete(marker);
        if (args[0] == "restore") {
            Install(Unpack(File.ReadAllBytes(Path.Combine(State, "previous.zip")), true));
        } else {
            string digest = args[2];
            Require(Regex.IsMatch(digest, "^[a-f0-9]{64}$"), "Invalid checksum.");
            string path = Path.Combine(State, digest + ".zip");
            byte[] bytes = File.ReadAllBytes(path);
            Require(Hash(bytes) == digest, "Invalid update checksum.");
            var files = Unpack(bytes, false);
            Require(Number(files) > Installed() || NeedsQsv(Number(files)), "Update is no longer newer.");
            Install(files);
            File.Delete(path);
        }
        Restart();
    }

    static void Bootstrap(string[] args)
    {
        string here = Path.GetDirectoryName(Me);
        Root = args.Length > 0 ? Path.GetFullPath(args[0]) : here;
        if (!Portable(Root) && args.Length == 0 && Portable(Path.Combine(here, "OBS-Pacing-R1")))
            Root = Path.Combine(here, "OBS-Pacing-R1");
        if (!Portable(Root)) {
            using (var dialog = new FolderBrowserDialog()) {
                dialog.Description = "今使っている Pacing 版のフォルダー（bin と core がある場所）を選択してください。";
                dialog.ShowNewFolderButton = false;
                if (dialog.ShowDialog() != DialogResult.OK) return;
                Root = dialog.SelectedPath;
            }
        }
        VerifyRoot();
        using (var input = Assembly.GetExecutingAssembly().GetManifestResourceStream("Pacing.zip"))
        using (var data = new MemoryStream()) {
            Require(input != null, "Use the Help menu in OBS to check for updates.");
            input.CopyTo(data);
            var files = Unpack(data.ToArray(), false);
            int build = Number(files);
            Require(build > Installed() || NeedsQsv(build), "同じか新しいバージョンが既に導入されています。");
            string question = Root + "\n\n実験版 R5." + build + " を導入して起動しますか？\nこのフォルダーだけ、本家の更新確認を実験版用に切り替えます。\n設定とシーンは保持されます。";
            if (MessageBox.Show(question, "Pacing Update", MessageBoxButtons.YesNo, MessageBoxIcon.Question) != DialogResult.Yes) return;
            Install(files);
            Restart();
        }
    }

#if SELFTEST
    static int Test(string path)
    {
        Func<int,string,string,object> fixture = (number, status, result) =>
            new Dictionary<string,object> { { "run_number", number }, { "status", status }, { "conclusion", result } };
        var pending = fixture(16, "in_progress", null);
        var failedRun = fixture(15, "completed", "failure");
        var canceled = fixture(14, "completed", "cancelled");
        var current = fixture(13, "completed", "success");
        var older = fixture(12, "completed", "success");
        Require(LatestSuccess(new[] { pending, older, failedRun, current, canceled }) == current,
                "Latest successful push not selected");
        Require(LatestSuccess(new[] { pending, failedRun, canceled }) == null &&
                LatestSuccess(new object[0]) == null, "Unfinished or failed push accepted");
        var next = Unpack(File.ReadAllBytes(path), false);
        Require(Number(next) == int.Parse(Environment.GetEnvironmentVariable("GITHUB_RUN_NUMBER")), "Wrong version");
        Root = Path.Combine(Path.GetTempPath(), "Pacing test 日本語 " + Guid.NewGuid());
        try {
            Directory.CreateDirectory(Path.GetDirectoryName(Obs));
            File.WriteAllText(Obs, "host");
            File.WriteAllText(At("portable_mode.txt"), "");
            File.WriteAllText(At("settings"), "unchanged");
            var original = Files.Take(6).Concat(Files.Where(k => k.StartsWith("core/obs-qsv11/", StringComparison.Ordinal))).ToArray();
            foreach (string key in original) {
                Directory.CreateDirectory(Path.GetDirectoryName(At(key)));
                File.WriteAllText(At(key), "old");
            }
            bool failed = false;
            using (var locked = File.Open(At(Files[1]), FileMode.Open, FileAccess.Read, FileShare.Read)) {
                try { Install(next); } catch (IOException) { failed = true; } catch (UnauthorizedAccessException) { failed = true; }
            }
            Require(failed && File.ReadAllText(At(Files[0])) == "old" && Installed() == 0, "Failed update leaked changes");
            Directory.CreateDirectory(Path.GetDirectoryName(At(Build)));
            File.WriteAllBytes(At(Build), next[Build]);
            Require(NeedsQsv(Number(next)), "Bridge update not detected.");
            Install(next);
            Require(!NeedsQsv(Number(next)), "Repeated bridge update.");
            Require(Installed() == Number(next) && Files.All(f => File.ReadAllBytes(At(f)).SequenceEqual(next[f])), "Install failed");
            var backup = File.ReadAllBytes(Path.Combine(State, "previous.zip"));
            failed = false;
            try { Unpack(backup, false); } catch (InvalidDataException) { failed = true; }
            Require(failed, "Incomplete package accepted");
            Install(Unpack(backup, true));
            Require(original.All(f => File.ReadAllText(At(f)) == "old") && Files.Except(original).Where(f => f != Build).All(f => !File.Exists(At(f))) && NeedsQsv(Number(next)), "Restore failed");
            Require(File.ReadAllText(At("settings")) == "unchanged" && File.ReadAllText(Obs) == "host", "Unrelated files changed");
            Console.WriteLine("PASS: install, lock failure rollback, incomplete package rejection and restore");
            return 0;
        } finally { Directory.Delete(Root, true); }
    }
#endif

    [STAThread]
    static int Main(string[] args)
    {
#if SELFTEST
        return Test(args[0]);
#else
        ServicePointManager.SecurityProtocol = SecurityProtocolType.Tls12;
        try {
            if (args.Length == 2 && args[0] == "check") Check(int.Parse(args[1]));
            else if (args.Length == 3 && (args[0] == "apply" || args[0] == "restore")) Apply(args);
            else Bootstrap(args);
            return 0;
        } catch (Exception ex) {
            if (args.Length > 0 && args[0] == "check") Print(new { error = ex.Message });
            else MessageBox.Show(ex.Message, "Pacing Update", MessageBoxButtons.OK, MessageBoxIcon.Error);
            return 1;
        }
#endif
    }
}
