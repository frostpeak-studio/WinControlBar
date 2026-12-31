using System.Net.Http;
using System.Runtime.InteropServices;
using System.Text.Json;
using System.Text.Json.Serialization;
using System.Text.RegularExpressions;

namespace WinControlBar.App.Services;

public enum UpdateCheckState
{
    Idle,
    Checking,
    UpToDate,
    UpdateAvailable,
    CrossEditionAvailable,
    UnsupportedOs,
    Error
}

public sealed class CompatibilityEntry
{
    [JsonPropertyName("minBuild")]
    public uint MinBuild { get; set; }

    [JsonPropertyName("maxBuild")]
    public uint MaxBuild { get; set; }

    [JsonPropertyName("tag")]
    public string Tag { get; set; } = "";
}

public sealed class UpdateCheckResult
{
    public UpdateCheckState State { get; init; } = UpdateCheckState.Idle;
    public string TargetTag { get; init; } = "";
    public string LatestVersion { get; init; } = "";
    public string DownloadUrl { get; init; } = "";
    public string ReleaseUrl { get; init; } = UpdateService.ReleasesPageUrl;
    public string ErrorMessage { get; init; } = "";
    public DateTime? CheckedUtc { get; init; }
}

public sealed class UpdateService
{
    public const string CurrentTag = "21H2";
    public const string CurrentVersion = "11.22631.2701.0100";
    public const uint MinSupportedBuild = 22000;
    public const uint MaxSupportedBuild = 26099;

    public const string CompatTableUrl = "https://raw.githubusercontent.com/frostpeak-studio/WinControlBar/main/compatibility.json";
    public const string ReleasesListApiUrl = "https://api.github.com/repos/frostpeak-studio/WinControlBar/releases?per_page=30";
    public const string ReleasesPageUrl = "https://github.com/frostpeak-studio/WinControlBar/releases";

    private static readonly HttpClient Http = CreateHttpClient();
    private readonly ConfigService _configService;
    private int _isChecking;

    public UpdateCheckResult LastResult { get; private set; } = new();

    public event Action? StateChanged;
    public event Action<string, string>? NotificationRequested;

    public UpdateService(ConfigService configService)
    {
        _configService = configService;
        if (DateTime.TryParse(_configService.Current.LastUpdateCheckUtc, out var dt))
        {
            LastResult = new UpdateCheckResult { State = UpdateCheckState.Idle, CheckedUtc = dt.ToUniversalTime() };
        }
    }

    private static HttpClient CreateHttpClient()
    {
        var client = new HttpClient { Timeout = TimeSpan.FromSeconds(12) };
        client.DefaultRequestHeaders.UserAgent.ParseAdd($"WinControlBar/{CurrentVersion}");
        client.DefaultRequestHeaders.Accept.ParseAdd("application/vnd.github+json");
        return client;
    }

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    private struct OSVERSIONINFOW
    {
        public uint dwOSVersionInfoSize;
        public uint dwMajorVersion;
        public uint dwMinorVersion;
        public uint dwBuildNumber;
        public uint dwPlatformId;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 128)]
        public string szCSDVersion;
    }

    [DllImport("ntdll.dll")]
    private static extern int RtlGetVersion(ref OSVERSIONINFOW versionInfo);

    public static (uint major, uint build) GetRealWindowsVersion()
    {
        var info = new OSVERSIONINFOW { dwOSVersionInfoSize = (uint)Marshal.SizeOf<OSVERSIONINFOW>() };
        if (RtlGetVersion(ref info) == 0)
        {
            return (info.dwMajorVersion, info.dwBuildNumber);
        }
        var v = Environment.OSVersion.Version;
        return ((uint)v.Major, (uint)v.Build);
    }

    public static bool IsCurrentOsSupported()
    {
        var (major, build) = GetRealWindowsVersion();
        return major == 10 && build >= MinSupportedBuild && build <= MaxSupportedBuild;
    }

    public void StartBackgroundCheckIfDue()
    {
        _ = Task.Run(async () =>
        {
            await Task.Delay(2500);
            bool needCheck = !IsCurrentOsSupported();
            if (!needCheck)
            {
                if (!DateTime.TryParse(_configService.Current.LastUpdateCheckUtc, out var last))
                {
                    needCheck = true;
                }
                else if ((DateTime.UtcNow - last.ToUniversalTime()).TotalDays >= 7.0)
                {
                    needCheck = true;
                }
            }

            if (needCheck)
            {
                await CheckForUpdatesAsync(notifyIfFound: true);
            }
        });
    }

    public async Task<UpdateCheckResult> CheckForUpdatesAsync(bool notifyIfFound = false)
    {
        if (Interlocked.Exchange(ref _isChecking, 1) == 1)
        {
            return LastResult;
        }

        try
        {
            LastResult = new UpdateCheckResult
            {
                State = UpdateCheckState.Checking,
                CheckedUtc = LastResult.CheckedUtc
            };
            StateChanged?.Invoke();

            var (major, build) = GetRealWindowsVersion();
            var table = await FetchCompatibilityTableAsync();

            CompatibilityEntry? matched = null;
            if (major == 10)
            {
                matched = table.FirstOrDefault(e => build >= e.MinBuild && build <= e.MaxBuild && !string.IsNullOrWhiteSpace(e.Tag));
            }

            if (matched == null)
            {
                var now = DateTime.UtcNow;
                SaveLastCheckTime(now);
                LastResult = new UpdateCheckResult
                {
                    State = UpdateCheckState.UnsupportedOs,
                    ReleaseUrl = ReleasesPageUrl,
                    CheckedUtc = now
                };
                StateChanged?.Invoke();
                return LastResult;
            }

            string targetTag = matched.Tag.Trim();
            bool isCrossEdition = !string.Equals(targetTag, CurrentTag, StringComparison.OrdinalIgnoreCase);

            string json = await GetStringWithRetryAsync(ReleasesListApiUrl);
            using var doc = JsonDocument.Parse(json);
            if (doc.RootElement.ValueKind != JsonValueKind.Array)
            {
                throw new InvalidOperationException("Invalid GitHub releases response");
            }

            string archSuffix = RuntimeInformation.ProcessArchitecture == Architecture.Arm64 ? "-arm64.exe" : "-x64.exe";
            string releaseUrl = ReleasesPageUrl;
            string downloadUrl = "";
            string remoteVerStr = "";
            Version? bestVersion = null;
            bool foundRelease = false;

            foreach (var rel in doc.RootElement.EnumerateArray())
            {
                if (rel.TryGetProperty("draft", out var draftProp) && draftProp.ValueKind == JsonValueKind.True) continue;
                if (rel.TryGetProperty("prerelease", out var preProp) && preProp.ValueKind == JsonValueKind.True) continue;

                string relTag = rel.TryGetProperty("tag_name", out var tagProp) && tagProp.ValueKind == JsonValueKind.String
                    ? tagProp.GetString()?.Trim() ?? ""
                    : "";
                if (!TagMatchesEdition(relTag, targetTag)) continue;

                string relHtmlUrl = rel.TryGetProperty("html_url", out var urlProp) && urlProp.ValueKind == JsonValueKind.String
                    ? urlProp.GetString() ?? ReleasesPageUrl
                    : ReleasesPageUrl;

                string relName = rel.TryGetProperty("name", out var nameProp) && nameProp.ValueKind == JsonValueKind.String
                    ? nameProp.GetString() ?? ""
                    : "";

                string candDownloadUrl = "";
                string candAssetName = "";
                if (rel.TryGetProperty("assets", out var assetsProp) && assetsProp.ValueKind == JsonValueKind.Array)
                {
                    string fallbackUrl = "";
                    string fallbackName = "";
                    foreach (var asset in assetsProp.EnumerateArray())
                    {
                        string aName = asset.TryGetProperty("name", out var an) ? an.GetString() ?? "" : "";
                        string aUrl = asset.TryGetProperty("browser_download_url", out var au) ? au.GetString() ?? "" : "";
                        if (string.IsNullOrEmpty(aUrl)) continue;

                        if (aName.EndsWith(archSuffix, StringComparison.OrdinalIgnoreCase))
                        {
                            candAssetName = aName;
                            candDownloadUrl = aUrl;
                            break;
                        }
                        if (string.IsNullOrEmpty(fallbackUrl) && aName.EndsWith(".exe", StringComparison.OrdinalIgnoreCase))
                        {
                            fallbackName = aName;
                            fallbackUrl = aUrl;
                        }
                    }
                    if (string.IsNullOrEmpty(candDownloadUrl) && !string.IsNullOrEmpty(fallbackUrl))
                    {
                        candAssetName = fallbackName;
                        candDownloadUrl = fallbackUrl;
                    }
                }

                string candVerStr = ExtractVersion(relTag);
                if (string.IsNullOrEmpty(candVerStr)) candVerStr = ExtractVersion(candAssetName);
                if (string.IsNullOrEmpty(candVerStr)) candVerStr = ExtractVersion(relName);
                Version.TryParse(candVerStr, out var candVer);

                if (!foundRelease ||
                    (candVer != null && (bestVersion == null || candVer > bestVersion)))
                {
                    foundRelease = true;
                    bestVersion = candVer;
                    remoteVerStr = candVerStr;
                    downloadUrl = candDownloadUrl;
                    releaseUrl = relHtmlUrl;
                }
            }

            if (!foundRelease)
            {
                throw new HttpRequestException($"No release found for {targetTag}");
            }

            UpdateCheckState state;
            if (isCrossEdition)
            {
                state = UpdateCheckState.CrossEditionAvailable;
            }
            else if (Version.TryParse(remoteVerStr, out var remoteVer) &&
                     Version.TryParse(CurrentVersion, out var localVer) &&
                     remoteVer > localVer)
            {
                state = UpdateCheckState.UpdateAvailable;
            }
            else
            {
                state = UpdateCheckState.UpToDate;
            }

            var checkedUtc = DateTime.UtcNow;
            SaveLastCheckTime(checkedUtc);

            LastResult = new UpdateCheckResult
            {
                State = state,
                TargetTag = targetTag,
                LatestVersion = remoteVerStr,
                DownloadUrl = downloadUrl,
                ReleaseUrl = releaseUrl,
                CheckedUtc = checkedUtc
            };
            StateChanged?.Invoke();

            if (notifyIfFound)
            {
                if (state == UpdateCheckState.CrossEditionAvailable)
                {
                    string verLabel = string.IsNullOrEmpty(remoteVerStr) ? targetTag : $"{targetTag} ({remoteVerStr})";
                    NotificationRequested?.Invoke(
                        Loc.T("upd_notify_cross_title"),
                        string.Format(Loc.T("upd_notify_cross_body"), verLabel));
                }
                else if (state == UpdateCheckState.UpdateAvailable)
                {
                    NotificationRequested?.Invoke(
                        Loc.T("upd_notify_title"),
                        string.Format(Loc.T("upd_notify_body"), remoteVerStr));
                }
            }

            return LastResult;
        }
        catch (Exception ex)
        {
            LastResult = new UpdateCheckResult
            {
                State = UpdateCheckState.Error,
                ErrorMessage = FormatFriendlyErrorCode(ex),
                ReleaseUrl = ReleasesPageUrl,
                CheckedUtc = LastResult.CheckedUtc
            };
            StateChanged?.Invoke();
            return LastResult;
        }
        finally
        {
            Interlocked.Exchange(ref _isChecking, 0);
        }
    }

    private static string FormatFriendlyErrorCode(Exception ex)
    {
        if (ex is HttpRequestException hre && hre.StatusCode.HasValue)
            return ((int)hre.StatusCode.Value).ToString();
        if (ex is TaskCanceledException or TimeoutException)
            return "TIMEOUT";
        if (ex is HttpRequestException)
            return "NET";
        return "ERR";
    }

    private static bool IsTransientStatus(System.Net.HttpStatusCode code)
    {
        int n = (int)code;
        return n == 408 || n == 429 || (n >= 500 && n <= 599);
    }

    private static async Task<string> GetStringWithRetryAsync(string url, int maxAttempts = 3)
    {
        Exception? lastEx = null;
        for (int attempt = 1; attempt <= maxAttempts; attempt++)
        {
            try
            {
                using var resp = await Http.GetAsync(url);
                if (resp.IsSuccessStatusCode)
                {
                    return await resp.Content.ReadAsStringAsync();
                }

                lastEx = new HttpRequestException($"HTTP {(int)resp.StatusCode}", null, resp.StatusCode);
                if (!IsTransientStatus(resp.StatusCode) || attempt == maxAttempts)
                {
                    throw lastEx;
                }
            }
            catch (HttpRequestException ex) when (attempt < maxAttempts && (!ex.StatusCode.HasValue || IsTransientStatus(ex.StatusCode.Value)))
            {
                lastEx = ex;
            }
            catch (TaskCanceledException ex) when (attempt < maxAttempts)
            {
                lastEx = ex;
            }

            await Task.Delay(attempt == 1 ? 400 : 900);
        }

        throw lastEx ?? new HttpRequestException("Request failed");
    }

    private static bool TagMatchesEdition(string releaseTag, string editionTag)
    {
        if (string.IsNullOrWhiteSpace(releaseTag) || string.IsNullOrWhiteSpace(editionTag)) return false;
        return releaseTag.StartsWith(editionTag, StringComparison.OrdinalIgnoreCase) && releaseTag.Length > editionTag.Length;
    }

    private async Task<List<CompatibilityEntry>> FetchCompatibilityTableAsync()
    {
        string json = await GetStringWithRetryAsync(CompatTableUrl);
        var parsed = JsonSerializer.Deserialize<List<CompatibilityEntry>>(json);
        if (parsed is not { Count: > 0 })
        {
            throw new InvalidOperationException("Invalid compatibility table");
        }
        return parsed;
    }

    private void SaveLastCheckTime(DateTime utcNow)
    {
        try
        {
            _configService.Current.LastUpdateCheckUtc = utcNow.ToString("O");
            _configService.Save(notifyHook: false);
        }
        catch { }
    }

    private static string ExtractVersion(string text)
    {
        if (string.IsNullOrEmpty(text)) return "";
        var m = Regex.Match(text, @"\d+\.\d+\.\d+\.\d+");
        return m.Success ? m.Value : "";
    }
}
