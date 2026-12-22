using System;
using System.Collections;
using System.Collections.Generic;
using System.IO;
using System.Net;
using System.Security.Cryptography;
using System.Text;
using System.Threading;

public enum UpdateCheckStatus {
    UpToDate,
    UpdateAvailable,
    LocalNewer,
    Failed,
    Canceled
}

public sealed class UpdateManifestInfo {
    public int SchemaVersion;
    public string Channel;
    public string Version;
    public string PublishedAt;
    public string ReleasePageUrl;
    public string AssetFileName;
    public long AssetSize;
    public string AssetSha256;
    public List<string> AssetUrls = new List<string>();
    public string NotesZh;
    public string NotesEn;
    public HashSet<string> SupportedHostSha256 = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
}

public sealed class UpdateCheckResult {
    public UpdateCheckStatus Status = UpdateCheckStatus.Failed;
    public string CurrentVersion = PackageIdentity.Version;
    public string LatestVersion;
    public string PublishedAt;
    public string ReleasePageUrl = UpdateChecker.ReleasesUrl;
    public string SourceFeedUrl;
    public string NotesZh;
    public string NotesEn;
    public string ErrorDetail;
    public bool CurrentHostKnown;
    public bool CurrentHostSupportedInLatest;
    public UpdateManifestInfo Manifest;

    public string LocalizedNotes {
        get {
            string primary = SetupLang.IsEnglish ? NotesEn : NotesZh;
            string secondary = SetupLang.IsEnglish ? NotesZh : NotesEn;
            return !String.IsNullOrWhiteSpace(primary) ? primary : (secondary ?? "");
        }
    }

    public Dictionary<string, object> ToMachineObject() {
        return new Dictionary<string, object> {
            { "exitCode", Status == UpdateCheckStatus.Failed ? 1 : 0 },
            { "status", Status.ToString() },
            { "updateAvailable", Status == UpdateCheckStatus.UpdateAvailable },
            { "currentVersion", CurrentVersion },
            { "latestVersion", LatestVersion },
            { "publishedAt", PublishedAt },
            { "releasePageUrl", ReleasePageUrl },
            { "sourceFeedUrl", SourceFeedUrl },
            { "assetFileName", Manifest != null ? Manifest.AssetFileName : null },
            { "assetSize", Manifest != null ? (object)Manifest.AssetSize : null },
            { "assetSha256", Manifest != null ? Manifest.AssetSha256 : null },
            { "currentHostKnown", CurrentHostKnown },
            { "currentHostSupportedInLatest", CurrentHostSupportedInLatest },
            { "notes", LocalizedNotes },
            { "error", ErrorDetail }
        };
    }
}

public static class UpdateChecker {
    public const string RepoUrl = "https://github.com/FinderBGG/csp-tool-plus";
    public const string ReleasesUrl = "https://github.com/FinderBGG/csp-tool-plus/releases";
    public const string PrimaryFeedUrl = "https://github.com/FinderBGG/csp-tool-plus/releases/latest/download/latest.json";
    public const string FallbackFeedUrl = "https://finderbgg.github.io/csp-tool-plus/latest.json";
    public const int MaxFeedBytes = 65536;
    public const long MaxInstallerBytes = 128L * 1024L * 1024L;
    public const int MaxRedirects = 5;

    static bool tlsConfigured;

    public static string[] DefaultFeedUrls() {
        return new[] { PrimaryFeedUrl, FallbackFeedUrl };
    }

    public static void EnsureTls12OrNewer() {
        if (tlsConfigured) return;
        try {
            // 3072 = TLS 1.2, 12288 = TLS 1.3 (on supported Windows builds)
            ServicePointManager.SecurityProtocol |= (SecurityProtocolType)3072 | (SecurityProtocolType)12288;
        } catch {
            try {
                ServicePointManager.SecurityProtocol |= (SecurityProtocolType)3072;
            } catch { }
        }
        tlsConfigured = true;
    }

    static bool TryParseSemVerPart(string s, int start, int len, out int val) {
        val = 0;
        if (len <= 0 || len > 5) return false;
        if (len > 1 && s[start] == '0') return false; // reject leading zeros
        int acc = 0;
        for (int i = 0; i < len; i++) {
            char c = s[start + i];
            if (c < '0' || c > '9') return false;
            acc = acc * 10 + (c - '0');
        }
        if (acc < 0 || acc > 65535) return false;
        val = acc;
        return true;
    }

    public static bool TryParseVersionTag(string text, out int major, out int minor, out int patch) {
        major = 0; minor = 0; patch = 0;
        if (String.IsNullOrEmpty(text) || text.Length < 5 || text.Length > 17) return false;
        int d1 = text.IndexOf('.');
        if (d1 <= 0) return false;
        int d2 = text.IndexOf('.', d1 + 1);
        if (d2 <= d1 + 1 || d2 >= text.Length - 1) return false;
        if (text.IndexOf('.', d2 + 1) >= 0) return false;
        int mj, mn, pt;
        if (!TryParseSemVerPart(text, 0, d1, out mj)) return false;
        if (!TryParseSemVerPart(text, d1 + 1, d2 - d1 - 1, out mn)) return false;
        if (!TryParseSemVerPart(text, d2 + 1, text.Length - d2 - 1, out pt)) return false;
        major = mj;
        minor = mn;
        patch = pt;
        return true;
    }

    public static int CompareVersionTags(string a, string b) {
        int mja, mna, pta, mjb, mnb, ptb;
        if (!TryParseVersionTag(a, out mja, out mna, out pta))
            throw new FormatException("Invalid version tag: " + a);
        if (!TryParseVersionTag(b, out mjb, out mnb, out ptb))
            throw new FormatException("Invalid version tag: " + b);
        if (mja != mjb) return mja < mjb ? -1 : 1;
        if (mna != mnb) return mna < mnb ? -1 : 1;
        if (pta != ptb) return pta < ptb ? -1 : 1;
        return 0;
    }

    static bool IsHex64Lower(string s) {
        if (String.IsNullOrEmpty(s) || s.Length != 64) return false;
        for (int i = 0; i < 64; i++) {
            char c = s[i];
            if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
        }
        return true;
    }

    static bool HasUnsafeChars(string url) {
        if (String.IsNullOrWhiteSpace(url) || url.Length > 1024) return true;
        for (int i = 0; i < url.Length; i++) {
            char c = url[i];
            if (c <= 0x20 || c >= 0x7F || c == '"' || c == '<' || c == '>' || c == '\\') return true;
        }
        return false;
    }

    public static bool IsAllowedFeedUrl(string url, bool allowLoopbackForTests = false) {
        if (HasUnsafeChars(url)) return false;
        Uri uri;
        if (!Uri.TryCreate(url, UriKind.Absolute, out uri)) return false;
        if (!String.IsNullOrEmpty(uri.UserInfo)) return false;

        string host = (uri.Host ?? "").ToLowerInvariant();
        if (allowLoopbackForTests && String.Equals(uri.Scheme, "http", StringComparison.OrdinalIgnoreCase) && host == "127.0.0.1") {
            return String.IsNullOrEmpty(uri.Query) && String.IsNullOrEmpty(uri.Fragment);
        }
        if (!String.Equals(uri.Scheme, "https", StringComparison.OrdinalIgnoreCase)) return false;
        if (uri.Port != 443) return false;

        string path = uri.AbsolutePath ?? "";
        if (host == "github.com") {
            return String.IsNullOrEmpty(uri.Query) && String.IsNullOrEmpty(uri.Fragment) &&
                   path.StartsWith("/FinderBGG/csp-tool-plus/releases/", StringComparison.OrdinalIgnoreCase);
        }
        if (host == "finderbgg.github.io") {
            return String.IsNullOrEmpty(uri.Query) && String.IsNullOrEmpty(uri.Fragment) &&
                   path.StartsWith("/csp-tool-plus/", StringComparison.OrdinalIgnoreCase);
        }
        if (host == "raw.githubusercontent.com") {
            return String.IsNullOrEmpty(uri.Query) && String.IsNullOrEmpty(uri.Fragment) &&
                   path.StartsWith("/FinderBGG/csp-tool-plus/", StringComparison.OrdinalIgnoreCase);
        }
        if (host == "objects.githubusercontent.com" || host == "release-assets.githubusercontent.com") {
            return String.IsNullOrEmpty(uri.Fragment) && path.Length > 1;
        }
        return false;
    }

    public static bool IsAllowedAssetUrl(string url, bool allowLoopbackForTests = false) {
        if (HasUnsafeChars(url)) return false;
        Uri uri;
        if (!Uri.TryCreate(url, UriKind.Absolute, out uri)) return false;
        if (!String.IsNullOrEmpty(uri.UserInfo)) return false;

        string host = (uri.Host ?? "").ToLowerInvariant();
        if (allowLoopbackForTests && String.Equals(uri.Scheme, "http", StringComparison.OrdinalIgnoreCase) && host == "127.0.0.1") {
            return String.IsNullOrEmpty(uri.Fragment);
        }
        if (!String.Equals(uri.Scheme, "https", StringComparison.OrdinalIgnoreCase)) return false;
        if (uri.Port != 443) return false;

        string path = uri.AbsolutePath ?? "";
        if (host == "github.com") {
            return String.IsNullOrEmpty(uri.Query) && String.IsNullOrEmpty(uri.Fragment) &&
                   path.StartsWith("/FinderBGG/csp-tool-plus/releases/download/", StringComparison.OrdinalIgnoreCase);
        }
        if (host == "objects.githubusercontent.com" || host == "release-assets.githubusercontent.com") {
            return String.IsNullOrEmpty(uri.Fragment) && path.Length > 1;
        }
        return false;
    }

    public static bool IsAllowedReleasePageUrl(string url) {
        if (HasUnsafeChars(url)) return false;
        Uri uri;
        if (!Uri.TryCreate(url, UriKind.Absolute, out uri)) return false;
        if (!String.Equals(uri.Scheme, "https", StringComparison.OrdinalIgnoreCase)) return false;
        if (uri.Port != 443 || !String.IsNullOrEmpty(uri.UserInfo) || !String.IsNullOrEmpty(uri.Query) || !String.IsNullOrEmpty(uri.Fragment))
            return false;
        if (!String.Equals(uri.Host, "github.com", StringComparison.OrdinalIgnoreCase)) return false;
        string path = uri.AbsolutePath ?? "";
        return String.Equals(path, "/FinderBGG/csp-tool-plus/releases", StringComparison.OrdinalIgnoreCase) ||
               path.StartsWith("/FinderBGG/csp-tool-plus/releases/", StringComparison.OrdinalIgnoreCase);
    }

    public static UpdateManifestInfo ParseManifest(string jsonText, bool allowLoopbackAssetUrlsForTests = false) {
        if (String.IsNullOrWhiteSpace(jsonText))
            throw new InvalidDataException("Update manifest is empty.");
        if (Encoding.UTF8.GetByteCount(jsonText) > MaxFeedBytes)
            throw new InvalidDataException("Update manifest exceeds 64 KiB limit.");

        var root = Engine.Json.DeserializeObject(jsonText) as IDictionary<string, object>;
        if (root == null) throw new InvalidDataException("Update manifest root must be a JSON object.");

        int schema;
        if (!TryGetInt(root, "schemaVersion", out schema) || schema != 1)
            throw new InvalidDataException("Unsupported update manifest schemaVersion.");

        string channel = GetString(root, "channel");
        if (!String.Equals(channel, "stable", StringComparison.Ordinal))
            throw new InvalidDataException("Unsupported update channel.");

        string ver = GetString(root, "version");
        int mj, mn, pt;
        if (!TryParseVersionTag(ver, out mj, out mn, out pt))
            throw new InvalidDataException("Invalid version tag in update manifest.");

        string pub = GetString(root, "publishedAt");
        if (String.IsNullOrEmpty(pub) || pub.Length < 10 || pub.Length > 40)
            throw new InvalidDataException("Invalid publishedAt timestamp.");

        string relPage = GetString(root, "releasePageUrl");
        if (!IsAllowedReleasePageUrl(relPage))
            throw new InvalidDataException("Untrusted releasePageUrl in update manifest.");

        var assetObj = root.ContainsKey("asset") ? root["asset"] as IDictionary<string, object> : null;
        if (assetObj == null) throw new InvalidDataException("Missing asset section in update manifest.");

        string fileName = GetString(assetObj, "fileName");
        if (String.IsNullOrEmpty(fileName) || !fileName.EndsWith("-Setup.exe", StringComparison.Ordinal) ||
            fileName.Contains("/") || fileName.Contains("\\") || fileName.Contains("..") || fileName.Length > 160)
            throw new InvalidDataException("Invalid asset.fileName in update manifest.");

        long size;
        if (!TryGetLong(assetObj, "size", out size) || size < 100000L || size > MaxInstallerBytes)
            throw new InvalidDataException("Invalid asset.size in update manifest.");

        string sha = GetString(assetObj, "sha256");
        if (!IsHex64Lower(sha))
            throw new InvalidDataException("Invalid asset.sha256 in update manifest.");

        var urlsRaw = assetObj.ContainsKey("urls") ? assetObj["urls"] as IEnumerable : null;
        if (urlsRaw == null) throw new InvalidDataException("Missing asset.urls in update manifest.");
        var urls = new List<string>();
        foreach (object item in urlsRaw) {
            string u = item as string;
            if (String.IsNullOrEmpty(u)) throw new InvalidDataException("Non-string entry in asset.urls.");
            Uri parsed;
            if (!Uri.TryCreate(u, UriKind.Absolute, out parsed))
                throw new InvalidDataException("Malformed URL in asset.urls.");
            if (!String.Equals(parsed.Scheme, "https", StringComparison.OrdinalIgnoreCase) &&
                !(allowLoopbackAssetUrlsForTests && String.Equals(parsed.Scheme, "http", StringComparison.OrdinalIgnoreCase) && parsed.Host == "127.0.0.1"))
                throw new InvalidDataException("asset.urls must use HTTPS.");
            urls.Add(u);
        }
        if (urls.Count < 1 || urls.Count > 4)
            throw new InvalidDataException("asset.urls must contain 1 to 4 entries.");

        var mf = new UpdateManifestInfo {
            SchemaVersion = schema,
            Channel = channel,
            Version = ver,
            PublishedAt = pub,
            ReleasePageUrl = relPage,
            AssetFileName = fileName,
            AssetSize = size,
            AssetSha256 = sha,
            AssetUrls = urls
        };

        var notesObj = root.ContainsKey("notes") ? root["notes"] as IDictionary<string, object> : null;
        if (notesObj != null) {
            string zh = GetString(notesObj, "zh-CN");
            string en = GetString(notesObj, "en-US");
            if (zh != null && zh.Length <= 4000) mf.NotesZh = zh;
            if (en != null && en.Length <= 4000) mf.NotesEn = en;
        }

        var hostsRaw = root.ContainsKey("supportedHostSha256") ? root["supportedHostSha256"] as IEnumerable : null;
        if (hostsRaw != null) {
            int count = 0;
            foreach (object item in hostsRaw) {
                if (++count > 256) throw new InvalidDataException("supportedHostSha256 exceeds limit.");
                string h = item as string;
                if (!IsHex64Lower(h)) throw new InvalidDataException("Invalid hash in supportedHostSha256.");
                mf.SupportedHostSha256.Add(h);
            }
        }

        return mf;
    }

    static string GetString(IDictionary<string, object> dict, string key) {
        object v;
        return dict.TryGetValue(key, out v) ? v as string : null;
    }

    static bool TryGetInt(IDictionary<string, object> dict, string key, out int value) {
        value = 0;
        object v;
        if (!dict.TryGetValue(key, out v) || v == null || v is bool) return false;
        if (v is int) { value = (int)v; return true; }
        if (v is long) { long l = (long)v; if (l < int.MinValue || l > int.MaxValue) return false; value = (int)l; return true; }
        return false;
    }

    static bool TryGetLong(IDictionary<string, object> dict, string key, out long value) {
        value = 0;
        object v;
        if (!dict.TryGetValue(key, out v) || v == null || v is bool) return false;
        if (v is int) { value = (int)v; return true; }
        if (v is long) { value = (long)v; return true; }
        return false;
    }

    public static string FetchFeedText(string startUrl, bool allowLoopbackForTests = false) {
        EnsureTls12OrNewer();
        string currentUrl = startUrl;
        for (int hop = 0; hop <= MaxRedirects; hop++) {
            if (!IsAllowedFeedUrl(currentUrl, allowLoopbackForTests))
                throw new InvalidOperationException("Blocked untrusted or non-HTTPS update feed URL.");

            var req = (HttpWebRequest)WebRequest.Create(currentUrl);
            req.Method = "GET";
            req.AllowAutoRedirect = false;
            req.KeepAlive = false;
            req.Timeout = 8000;
            req.ReadWriteTimeout = 8000;
            req.Accept = "application/json";
            req.UserAgent = "CSPToolPLUS-Updater/" + PackageIdentity.Version;
            req.Headers.Add(HttpRequestHeader.CacheControl, "no-cache");

            using (var resp = (HttpWebResponse)req.GetResponse()) {
                int code = (int)resp.StatusCode;
                if (code == 301 || code == 302 || code == 303 || code == 307 || code == 308) {
                    string loc = resp.Headers["Location"];
                    if (String.IsNullOrEmpty(loc) || hop == MaxRedirects)
                        throw new InvalidOperationException("Redirect limit exceeded or missing Location header.");
                    Uri nextUri;
                    if (!Uri.TryCreate(new Uri(currentUrl), loc, out nextUri))
                        throw new InvalidOperationException("Malformed redirect target.");
                    currentUrl = nextUri.AbsoluteUri;
                    continue;
                }
                if (code != 200)
                    throw new InvalidOperationException("HTTP " + code);

                using (var stream = resp.GetResponseStream())
                using (var ms = new MemoryStream()) {
                    if (stream == null) throw new InvalidDataException("Empty response stream.");
                    byte[] buf = new byte[4096];
                    int read;
                    while ((read = stream.Read(buf, 0, buf.Length)) > 0) {
                        if (ms.Length + read > MaxFeedBytes)
                            throw new InvalidDataException("Update manifest exceeds 64 KiB limit.");
                        ms.Write(buf, 0, read);
                    }
                    return new UTF8Encoding(false, true).GetString(ms.ToArray());
                }
            }
        }
        throw new InvalidOperationException("Too many redirects.");
    }

    public static UpdateCheckResult CheckForUpdates(
        string currentVersion,
        string currentHostSha256 = null,
        string[] feedUrls = null,
        Func<string, string> customFetcher = null,
        bool allowLoopbackForTests = false) {
        var result = new UpdateCheckResult {
            CurrentVersion = String.IsNullOrEmpty(currentVersion) ? PackageIdentity.Version : currentVersion,
            ReleasePageUrl = ReleasesUrl
        };

        int cmj, cmn, cpt;
        if (!TryParseVersionTag(result.CurrentVersion, out cmj, out cmn, out cpt)) {
            result.Status = UpdateCheckStatus.Failed;
            result.ErrorDetail = "Invalid local version tag.";
            return result;
        }

        string hostLower = String.IsNullOrWhiteSpace(currentHostSha256) ? null : currentHostSha256.Trim().ToLowerInvariant();
        result.CurrentHostKnown = IsHex64Lower(hostLower);

        string[] feeds = (feedUrls != null && feedUrls.Length > 0) ? feedUrls : DefaultFeedUrls();
        string lastError = "Network unreachable.";

        foreach (string url in feeds) {
            if (!IsAllowedFeedUrl(url, allowLoopbackForTests)) {
                lastError = "Blocked untrusted feed URL.";
                continue;
            }
            try {
                string body = customFetcher != null ? customFetcher(url) : FetchFeedText(url, allowLoopbackForTests);
                var mf = ParseManifest(body, allowLoopbackForTests);
                int cmp = CompareVersionTags(mf.Version, result.CurrentVersion);

                result.Manifest = mf;
                result.LatestVersion = mf.Version;
                result.PublishedAt = mf.PublishedAt;
                result.ReleasePageUrl = mf.ReleasePageUrl;
                result.SourceFeedUrl = url;
                result.NotesZh = mf.NotesZh;
                result.NotesEn = mf.NotesEn;
                result.ErrorDetail = null;
                if (result.CurrentHostKnown)
                    result.CurrentHostSupportedInLatest = mf.SupportedHostSha256.Contains(hostLower);

                if (cmp > 0) result.Status = UpdateCheckStatus.UpdateAvailable;
                else if (cmp == 0) result.Status = UpdateCheckStatus.UpToDate;
                else result.Status = UpdateCheckStatus.LocalNewer;
                return result;
            } catch (Exception ex) {
                lastError = ex.Message;
            }
        }

        result.Status = UpdateCheckStatus.Failed;
        result.ErrorDetail = lastError;
        return result;
    }

    public static string DownloadAndVerifyInstaller(
        UpdateManifestInfo manifest,
        string destinationDir,
        Action<long, long> onProgress = null,
        CancellationToken cancel = default(CancellationToken),
        bool allowLoopbackForTests = false) {
        if (manifest == null) throw new ArgumentNullException("manifest");
        if (String.IsNullOrWhiteSpace(destinationDir)) throw new ArgumentNullException("destinationDir");
        EnsureTls12OrNewer();

        Directory.CreateDirectory(destinationDir);
        string finalPath = Path.Combine(destinationDir, manifest.AssetFileName);
        string partPath = finalPath + ".part";
        Exception lastErr = null;

        foreach (string candidate in manifest.AssetUrls) {
            if (!IsAllowedAssetUrl(candidate, allowLoopbackForTests)) {
                lastErr = new InvalidOperationException("Skipped untrusted asset download URL.");
                continue;
            }
            try {
                if (File.Exists(partPath)) File.Delete(partPath);
                DownloadSingleVerified(candidate, partPath, manifest.AssetSize, manifest.AssetSha256, onProgress, cancel, allowLoopbackForTests);
                if (File.Exists(finalPath)) File.Delete(finalPath);
                File.Move(partPath, finalPath);
                return finalPath;
            } catch (OperationCanceledException) {
                try { if (File.Exists(partPath)) File.Delete(partPath); } catch { }
                throw;
            } catch (Exception ex) {
                lastErr = ex;
                try { if (File.Exists(partPath)) File.Delete(partPath); } catch { }
            }
        }

        throw lastErr ?? new InvalidOperationException("No trusted download URL succeeded.");
    }

    static void DownloadSingleVerified(
        string startUrl,
        string partPath,
        long expectedSize,
        string expectedSha256,
        Action<long, long> onProgress,
        CancellationToken cancel,
        bool allowLoopbackForTests) {
        string currentUrl = startUrl;
        for (int hop = 0; hop <= MaxRedirects; hop++) {
            cancel.ThrowIfCancellationRequested();
            if (!IsAllowedAssetUrl(currentUrl, allowLoopbackForTests))
                throw new InvalidOperationException("Blocked untrusted redirect during installer download.");

            var req = (HttpWebRequest)WebRequest.Create(currentUrl);
            req.Method = "GET";
            req.AllowAutoRedirect = false;
            req.KeepAlive = false;
            req.Timeout = 15000;
            req.ReadWriteTimeout = 20000;
            req.UserAgent = "CSPToolPLUS-Updater/" + PackageIdentity.Version;

            using (var resp = (HttpWebResponse)req.GetResponse()) {
                int code = (int)resp.StatusCode;
                if (code == 301 || code == 302 || code == 303 || code == 307 || code == 308) {
                    string loc = resp.Headers["Location"];
                    if (String.IsNullOrEmpty(loc) || hop == MaxRedirects)
                        throw new InvalidOperationException("Redirect limit exceeded during download.");
                    Uri nextUri;
                    if (!Uri.TryCreate(new Uri(currentUrl), loc, out nextUri))
                        throw new InvalidOperationException("Malformed download redirect target.");
                    currentUrl = nextUri.AbsoluteUri;
                    continue;
                }
                if (code != 200) throw new InvalidOperationException("HTTP " + code);

                using (var net = resp.GetResponseStream())
                using (var fs = new FileStream(partPath, FileMode.Create, FileAccess.Write, FileShare.None))
                using (var sha = SHA256.Create()) {
                    if (net == null) throw new InvalidDataException("Empty download stream.");
                    byte[] buf = new byte[65536];
                    long total = 0;
                    bool checkedMz = false;
                    int n;
                    while ((n = net.Read(buf, 0, buf.Length)) > 0) {
                        cancel.ThrowIfCancellationRequested();
                        if (!checkedMz) {
                            if (n < 2 || buf[0] != (byte)'M' || buf[1] != (byte)'Z')
                                throw new InvalidDataException("Downloaded file is not a valid Windows PE executable.");
                            checkedMz = true;
                        }
                        total += n;
                        if (total > expectedSize || total > MaxInstallerBytes)
                            throw new InvalidDataException("Downloaded file exceeded declared manifest size.");
                        sha.TransformBlock(buf, 0, n, null, 0);
                        fs.Write(buf, 0, n);
                        if (onProgress != null) onProgress(total, expectedSize);
                    }
                    sha.TransformFinalBlock(new byte[0], 0, 0);
                    fs.Flush();

                    if (total != expectedSize)
                        throw new InvalidDataException(String.Format("Downloaded size mismatch: expected {0} B, got {1} B.", expectedSize, total));
                    string actualSha = BitConverter.ToString(sha.Hash).Replace("-", "").ToLowerInvariant();
                    if (!String.Equals(actualSha, expectedSha256, StringComparison.OrdinalIgnoreCase))
                        throw new InvalidDataException("Downloaded installer SHA-256 verification failed.");
                    return;
                }
            }
        }
        throw new InvalidOperationException("Too many redirects during download.");
    }

    public static string FormatCheckSummary(UpdateCheckResult res) {
        if (res == null) return "";
        var sb = new StringBuilder();
        if (res.Status == UpdateCheckStatus.UpdateAvailable) {
            sb.AppendLine(SetupLang.F(
                "发现新版本：{0}（当前版本：{1}）",
                "Update available: {0} (current version: {1})",
                res.LatestVersion, res.CurrentVersion));
            if (!String.IsNullOrEmpty(res.PublishedAt))
                sb.AppendLine(SetupLang.F("发布时间：{0}", "Published: {0}", res.PublishedAt));
            if (res.Manifest != null)
                sb.AppendLine(SetupLang.F(
                    "安装包：{0}（{1:N0} B）",
                    "Installer: {0} ({1:N0} B)",
                    res.Manifest.AssetFileName, res.Manifest.AssetSize));
            if (res.CurrentHostKnown) {
                sb.AppendLine(res.CurrentHostSupportedInLatest
                    ? SetupLang.T("主程序兼容性：新版本支持当前所选主程序。", "Host compatibility: The new release supports your selected host.")
                    : SetupLang.T("主程序兼容性：新版本暂未包含当前所选主程序的配置。", "Host compatibility: Your selected host is not listed in the new release."));
            }
            if (!String.IsNullOrWhiteSpace(res.LocalizedNotes)) {
                sb.AppendLine();
                sb.AppendLine(SetupLang.T("更新说明：", "Release notes:"));
                sb.AppendLine(res.LocalizedNotes);
            }
        } else if (res.Status == UpdateCheckStatus.UpToDate) {
            sb.AppendLine(SetupLang.F(
                "当前已是最新版本：{0}",
                "You are already on the latest version: {0}",
                res.CurrentVersion));
            if (!String.IsNullOrEmpty(res.PublishedAt))
                sb.AppendLine(SetupLang.F("发布时间：{0}", "Published: {0}", res.PublishedAt));
        } else if (res.Status == UpdateCheckStatus.LocalNewer) {
            sb.AppendLine(SetupLang.F(
                "当前版本（{0}）高于线上最新正式版（{1}）。",
                "Current version ({0}) is newer than the latest public release ({1}).",
                res.CurrentVersion, res.LatestVersion));
        } else {
            sb.AppendLine(SetupLang.F(
                "检查更新失败（当前版本：{0}）：{1}",
                "Update check failed (current version: {0}): {1}",
                res.CurrentVersion, res.ErrorDetail ?? ""));
            sb.AppendLine(SetupLang.T(
                "您可手动打开发布页查看最新版本：",
                "You can open the official Releases page manually:") + " " + ReleasesUrl);
        }
        return sb.ToString().TrimEnd();
    }
}
