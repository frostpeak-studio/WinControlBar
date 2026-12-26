using System.Buffers.Binary;
using System.Runtime.InteropServices;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Media.Imaging;
using Windows.Graphics.Imaging;
using Windows.Storage;
using Windows.Storage.Streams;

namespace WinControlBar.App.Services;

public static class IconService
{
    public static readonly string IconsDir = Path.Combine(ConfigService.DataDir, "icons");

    private static List<string>? _cachedSystemGlyphs;

    public static IReadOnlyList<string> GetAllSystemFluentGlyphs()
    {
        if (_cachedSystemGlyphs != null) return _cachedSystemGlyphs;

        var set = new SortedSet<int>();
        string fontPath = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.Fonts), "SegoeIcons.ttf");
        if (!File.Exists(fontPath))
        {
            fontPath = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.Fonts), "segmdl2.ttf");
        }

        try
        {
            if (File.Exists(fontPath))
            {
                byte[] data = File.ReadAllBytes(fontPath);
                ParseTrueTypeCmapPua(data, set);
            }
        }
        catch { }

        if (set.Count == 0)
        {

            int[] fallback = { 0xE722, 0xE72E, 0xE7F4, 0xE9D9, 0xE77F, 0xE756, 0xE713, 0xE767, 0xE7E8, 0xE71D, 0xE8EF, 0xE70B, 0xE734 };
            foreach (int cp in fallback) set.Add(cp);
        }

        _cachedSystemGlyphs = set.Select(cp => char.ConvertFromUtf32(cp)).ToList();
        return _cachedSystemGlyphs;
    }

    private static void ParseTrueTypeCmapPua(byte[] data, SortedSet<int> outCodepoints)
    {
        if (data.Length < 12) return;
        ushort numTables = BinaryPrimitives.ReadUInt16BigEndian(data.AsSpan(4, 2));
        uint cmapOffset = 0, cmapLen = 0;

        for (int i = 0; i < numTables; i++)
        {
            int recOff = 12 + i * 16;
            if (recOff + 16 > data.Length) break;
            if (data[recOff] == (byte)'c' && data[recOff + 1] == (byte)'m' &&
                data[recOff + 2] == (byte)'a' && data[recOff + 3] == (byte)'p')
            {
                cmapOffset = BinaryPrimitives.ReadUInt32BigEndian(data.AsSpan(recOff + 8, 4));
                cmapLen = BinaryPrimitives.ReadUInt32BigEndian(data.AsSpan(recOff + 12, 4));
                break;
            }
        }

        if (cmapOffset == 0 || cmapOffset + 4 > data.Length) return;
        ushort numSubtables = BinaryPrimitives.ReadUInt16BigEndian(data.AsSpan((int)cmapOffset + 2, 2));

        uint bestSubOffset = 0;
        int bestPriority = -1;
        for (int i = 0; i < numSubtables; i++)
        {
            int recOff = (int)cmapOffset + 4 + i * 8;
            if (recOff + 8 > data.Length) break;
            ushort platformId = BinaryPrimitives.ReadUInt16BigEndian(data.AsSpan(recOff, 2));
            ushort encodingId = BinaryPrimitives.ReadUInt16BigEndian(data.AsSpan(recOff + 2, 2));
            uint relOff = BinaryPrimitives.ReadUInt32BigEndian(data.AsSpan(recOff + 4, 4));

            int prio = (platformId == 3 && encodingId == 10) ? 4
                     : (platformId == 0 && encodingId == 4) ? 3
                     : (platformId == 3 && encodingId == 1) ? 2
                     : (platformId == 0 && encodingId == 3) ? 1 : 0;
            if (prio > bestPriority)
            {
                bestPriority = prio;
                bestSubOffset = cmapOffset + relOff;
            }
        }

        if (bestSubOffset == 0 || bestSubOffset + 4 > data.Length) return;
        ushort format = BinaryPrimitives.ReadUInt16BigEndian(data.AsSpan((int)bestSubOffset, 2));

        if (format == 4 && bestSubOffset + 14 <= data.Length)
        {
            int segCount = BinaryPrimitives.ReadUInt16BigEndian(data.AsSpan((int)bestSubOffset + 6, 2)) / 2;
            int endCodesOff = (int)bestSubOffset + 14;
            int startCodesOff = endCodesOff + segCount * 2 + 2;
            if (startCodesOff + segCount * 2 > data.Length) return;

            for (int s = 0; s < segCount; s++)
            {
                int endCp = BinaryPrimitives.ReadUInt16BigEndian(data.AsSpan(endCodesOff + s * 2, 2));
                int startCp = BinaryPrimitives.ReadUInt16BigEndian(data.AsSpan(startCodesOff + s * 2, 2));
                if (endCp < 0xE000 || startCp > 0xF8FF) continue;
                int lo = Math.Max(startCp, 0xE000);
                int hi = Math.Min(endCp, 0xF8FF);
                for (int cp = lo; cp <= hi; cp++) outCodepoints.Add(cp);
            }
        }
        else if (format == 12 && bestSubOffset + 16 <= data.Length)
        {
            uint numGroups = BinaryPrimitives.ReadUInt32BigEndian(data.AsSpan((int)bestSubOffset + 12, 4));
            int groupsOff = (int)bestSubOffset + 16;
            for (uint g = 0; g < numGroups; g++)
            {
                int gOff = groupsOff + (int)g * 12;
                if (gOff + 12 > data.Length) break;
                uint startCp = BinaryPrimitives.ReadUInt32BigEndian(data.AsSpan(gOff, 4));
                uint endCp = BinaryPrimitives.ReadUInt32BigEndian(data.AsSpan(gOff + 4, 4));
                if (endCp < 0xE000 || startCp > 0xF8FF) continue;
                uint lo = Math.Max(startCp, 0xE000u);
                uint hi = Math.Min(endCp, 0xF8FFu);
                for (uint cp = lo; cp <= hi; cp++) outCodepoints.Add((int)cp);
            }
        }
    }

    public sealed record ImportedCustomIcon(string DarkPath, string LightPath, bool WasCropped);

    public static async Task<ImportedCustomIcon> ImportCustomImageAsync(string sourcePath)
    {
        Directory.CreateDirectory(IconsDir);

        var file = await StorageFile.GetFileFromPathAsync(sourcePath);
        using IRandomAccessStream inStream = await file.OpenAsync(FileAccessMode.Read);
        var decoder = await BitmapDecoder.CreateAsync(inStream);

        uint srcW = decoder.PixelWidth;
        uint srcH = decoder.PixelHeight;
        bool wasCropped = srcW != srcH;

        uint side = Math.Min(srcW, srcH);
        uint cropX = (srcW - side) / 2;
        uint cropY = (srcH - side) / 2;

        const uint targetSize = 64;

        double scale = (double)targetSize / side;
        uint scaledW = Math.Max(targetSize, (uint)Math.Round(srcW * scale));
        uint scaledH = Math.Max(targetSize, (uint)Math.Round(srcH * scale));
        uint scaledCropX = (uint)Math.Min(scaledW - targetSize, Math.Round(cropX * scale));
        uint scaledCropY = (uint)Math.Min(scaledH - targetSize, Math.Round(cropY * scale));

        var transform = new BitmapTransform
        {
            ScaledWidth = scaledW,
            ScaledHeight = scaledH,
            InterpolationMode = BitmapInterpolationMode.Fant,
            Bounds = new BitmapBounds
            {
                X = scaledCropX,
                Y = scaledCropY,
                Width = targetSize,
                Height = targetSize
            }
        };

        var pixelData = await decoder.GetPixelDataAsync(
            BitmapPixelFormat.Bgra8,
            BitmapAlphaMode.Straight,
            transform,
            ExifOrientationMode.RespectExifOrientation,
            ColorManagementMode.DoNotColorManage);

        byte[] src = pixelData.DetachPixelData();
        int pixelCount = (int)(targetSize * targetSize);

        int transparentCount = 0;
        for (int i = 0; i < pixelCount; i++)
        {
            if (src[i * 4 + 3] < 240) transparentCount++;
        }
        bool hasTransparency = transparentCount > (pixelCount / 20);

        byte[] darkPixels = new byte[src.Length];
        byte[] lightPixels = new byte[src.Length];

        if (hasTransparency)
        {

            for (int i = 0; i < pixelCount; i++)
            {
                int off = i * 4;
                byte a = src[off + 3];
                darkPixels[off] = 255;
                darkPixels[off + 1] = 255;
                darkPixels[off + 2] = 255;
                darkPixels[off + 3] = a;

                lightPixels[off] = 0;
                lightPixels[off + 1] = 0;
                lightPixels[off + 2] = 0;
                lightPixels[off + 3] = a;
            }
        }
        else
        {

            long borderLumSum = 0;
            int borderCnt = 0;
            for (int y = 0; y < targetSize; y++)
            {
                for (int x = 0; x < targetSize; x++)
                {
                    if (x == 0 || y == 0 || x == targetSize - 1 || y == targetSize - 1)
                    {
                        int off = (int)(y * targetSize + x) * 4;
                        int lum = (src[off + 2] * 299 + src[off + 1] * 587 + src[off] * 114) / 1000;
                        borderLumSum += lum;
                        borderCnt++;
                    }
                }
            }
            bool lightBackground = borderCnt > 0 && (borderLumSum / borderCnt) >= 128;

            for (int i = 0; i < pixelCount; i++)
            {
                int off = i * 4;
                int lum = (src[off + 2] * 299 + src[off + 1] * 587 + src[off] * 114) / 1000;
                int rawStrength = lightBackground ? (255 - lum) : lum;

                int alpha = Math.Clamp((rawStrength - 28) * 255 / 195, 0, 255);

                darkPixels[off] = 255;
                darkPixels[off + 1] = 255;
                darkPixels[off + 2] = 255;
                darkPixels[off + 3] = (byte)alpha;

                lightPixels[off] = 0;
                lightPixels[off + 1] = 0;
                lightPixels[off + 2] = 0;
                lightPixels[off + 3] = (byte)alpha;
            }
        }

        string id = Guid.NewGuid().ToString("N")[..12];
        string darkPath = Path.Combine(IconsDir, $"icon_{id}_dark.png");
        string lightPath = Path.Combine(IconsDir, $"icon_{id}_light.png");

        await SaveBgraPngAsync(darkPath, darkPixels, targetSize, targetSize);
        await SaveBgraPngAsync(lightPath, lightPixels, targetSize, targetSize);

        return new ImportedCustomIcon(darkPath, lightPath, wasCropped);
    }

    private static readonly HashSet<string> ExecutableExtensions = new(StringComparer.OrdinalIgnoreCase)
    {
        ".exe", ".lnk", ".scr", ".cpl", ".com", ".msi"
    };

    public static bool IsExecutableTarget(string? rawTarget)
    {
        string path = CleanTargetPath(rawTarget);
        if (string.IsNullOrEmpty(path)) return false;
        string ext = Path.GetExtension(path);
        if (string.IsNullOrEmpty(ext))
        {

            return ResolveExecutablePath(path + ".exe") != null;
        }
        return ExecutableExtensions.Contains(ext);
    }

    private static string CleanTargetPath(string? rawTarget)
    {
        if (string.IsNullOrWhiteSpace(rawTarget)) return "";
        string s = rawTarget.Trim();
        if (s.StartsWith('"'))
        {
            int endQuote = s.IndexOf('"', 1);
            if (endQuote > 1) s = s.Substring(1, endQuote - 1);
            else s = s.Trim('"');
        }
        return Environment.ExpandEnvironmentVariables(s.Trim());
    }

    private static string? ResolveExecutablePath(string cleaned)
    {
        if (string.IsNullOrWhiteSpace(cleaned)) return null;
        if (File.Exists(cleaned)) return cleaned;
        if (Path.IsPathRooted(cleaned)) return null;

        var sb = new char[1024];
        uint len = SearchPathW(null, cleaned, ".exe", (uint)sb.Length, sb, IntPtr.Zero);
        if (len > 0 && len < sb.Length)
        {
            string found = new string(sb, 0, (int)len);
            if (File.Exists(found)) return found;
        }
        return null;
    }

    public static async Task<ImportedCustomIcon?> TryImportExecutableIconAsync(string? rawTarget)
    {
        string cleaned = CleanTargetPath(rawTarget);
        string? resolved = ResolveExecutablePath(cleaned);
        if (resolved == null) return null;

        IntPtr hIcon = IntPtr.Zero;
        try
        {
            string ext = Path.GetExtension(resolved);
            if (string.Equals(ext, ".lnk", StringComparison.OrdinalIgnoreCase))
            {
                var shfi = new SHFILEINFOW();
                IntPtr res = SHGetFileInfoW(resolved, 0, ref shfi, (uint)Marshal.SizeOf<SHFILEINFOW>(),
                    SHGFI_ICON | SHGFI_LARGEICON);
                if (res != IntPtr.Zero) hIcon = shfi.hIcon;
            }
            else
            {

                uint iconCount = ExtractIconExW(resolved, -1, IntPtr.Zero, IntPtr.Zero, 0);
                if (iconCount == 0) return null;

                IntPtr[] icons = new IntPtr[1];
                uint[] ids = new uint[1];
                uint extracted = PrivateExtractIconsW(resolved, 0, 64, 64, icons, ids, 1, 0);
                if (extracted > 0 && icons[0] != IntPtr.Zero)
                {
                    hIcon = icons[0];
                }
                else
                {
                    IntPtr[] large = new IntPtr[1];
                    if (ExtractIconExW(resolved, 0, large, null, 1) > 0 && large[0] != IntPtr.Zero)
                        hIcon = large[0];
                }
            }

            if (hIcon == IntPtr.Zero) return null;

            byte[]? bgra = RenderHIconToBgra64(hIcon);
            if (bgra == null) return null;

            Directory.CreateDirectory(IconsDir);
            string id = Guid.NewGuid().ToString("N")[..12];
            string pngPath = Path.Combine(IconsDir, $"icon_exe_{id}.png");
            await SaveBgraPngAsync(pngPath, bgra, 64, 64);
            return new ImportedCustomIcon(pngPath, pngPath, false);
        }
        catch
        {
            return null;
        }
        finally
        {
            if (hIcon != IntPtr.Zero) DestroyIcon(hIcon);
        }
    }

    private static byte[]? RenderHIconToBgra64(IntPtr hIcon)
    {
        const int size = 64;
        IntPtr screenDc = GetDC(IntPtr.Zero);
        IntPtr memDc = CreateCompatibleDC(screenDc);
        IntPtr hBmp = IntPtr.Zero;
        IntPtr oldBmp = IntPtr.Zero;
        try
        {
            var bmi = new BITMAPINFO
            {
                bmiHeader = new BITMAPINFOHEADER
                {
                    biSize = (uint)Marshal.SizeOf<BITMAPINFOHEADER>(),
                    biWidth = size,
                    biHeight = -size,
                    biPlanes = 1,
                    biBitCount = 32,
                    biCompression = 0
                }
            };
            hBmp = CreateDIBSection(memDc, ref bmi, 0, out IntPtr bits, IntPtr.Zero, 0);
            if (hBmp == IntPtr.Zero || bits == IntPtr.Zero) return null;

            oldBmp = SelectObject(memDc, hBmp);
            int byteCount = size * size * 4;
            byte[] zeros = new byte[byteCount];
            Marshal.Copy(zeros, 0, bits, byteCount);

            if (!DrawIconEx(memDc, 0, 0, hIcon, size, size, 0, IntPtr.Zero, DI_NORMAL))
                return null;

            byte[] pixels = new byte[byteCount];
            Marshal.Copy(bits, pixels, 0, byteCount);

            bool anyAlpha = false;
            bool anyColor = false;
            for (int i = 0; i < byteCount; i += 4)
            {
                if (pixels[i + 3] != 0) anyAlpha = true;
                if (pixels[i] != 0 || pixels[i + 1] != 0 || pixels[i + 2] != 0) anyColor = true;
            }
            if (!anyAlpha && !anyColor) return null;

            if (!anyAlpha)
            {

                Marshal.Copy(zeros, 0, bits, byteCount);

                byte[] white = new byte[byteCount];
                Array.Fill(white, (byte)255);
                Marshal.Copy(white, 0, bits, byteCount);
                DrawIconEx(memDc, 0, 0, hIcon, size, size, 0, IntPtr.Zero, DI_MASK);
                byte[] mask = new byte[byteCount];
                Marshal.Copy(bits, mask, 0, byteCount);
                for (int i = 0; i < byteCount; i += 4)
                {
                    pixels[i + 3] = (byte)(255 - mask[i]);
                }
            }
            return pixels;
        }
        finally
        {
            if (oldBmp != IntPtr.Zero) SelectObject(memDc, oldBmp);
            if (hBmp != IntPtr.Zero) DeleteObject(hBmp);
            if (memDc != IntPtr.Zero) DeleteDC(memDc);
            if (screenDc != IntPtr.Zero) ReleaseDC(IntPtr.Zero, screenDc);
        }
    }

    private const uint SHGFI_ICON = 0x000000100;
    private const uint SHGFI_LARGEICON = 0x000000000;
    private const uint DI_MASK = 0x0001;
    private const uint DI_NORMAL = 0x0003;

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    private struct SHFILEINFOW
    {
        public IntPtr hIcon;
        public int iIcon;
        public uint dwAttributes;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 260)]
        public string szDisplayName;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 80)]
        public string szTypeName;
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct BITMAPINFOHEADER
    {
        public uint biSize;
        public int biWidth;
        public int biHeight;
        public ushort biPlanes;
        public ushort biBitCount;
        public uint biCompression;
        public uint biSizeImage;
        public int biXPelsPerMeter;
        public int biYPelsPerMeter;
        public uint biClrUsed;
        public uint biClrImportant;
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct BITMAPINFO
    {
        public BITMAPINFOHEADER bmiHeader;
        public uint bmiColors;
    }

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    private static extern uint SearchPathW(string? lpPath, string lpFileName, string? lpExtension, uint nBufferLength, [Out] char[] lpBuffer, IntPtr lpFilePart);

    [DllImport("shell32.dll", CharSet = CharSet.Unicode)]
    private static extern uint ExtractIconExW(string lpszFile, int nIconIndex, [Out] IntPtr[]? phiconLarge, [Out] IntPtr[]? phiconSmall, uint nIcons);

    [DllImport("shell32.dll", CharSet = CharSet.Unicode)]
    private static extern uint ExtractIconExW(string lpszFile, int nIconIndex, IntPtr phiconLarge, IntPtr phiconSmall, uint nIcons);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    private static extern uint PrivateExtractIconsW(string szFileName, int nIconIndex, int cxIcon, int cyIcon, [Out] IntPtr[] phicon, [Out] uint[] piconid, uint nIcons, uint flags);

    [DllImport("shell32.dll", CharSet = CharSet.Unicode)]
    private static extern IntPtr SHGetFileInfoW(string pszPath, uint dwFileAttributes, ref SHFILEINFOW psfi, uint cbFileInfo, uint uFlags);

    [DllImport("user32.dll")]
    private static extern bool DestroyIcon(IntPtr hIcon);

    [DllImport("user32.dll")]
    private static extern bool DrawIconEx(IntPtr hdc, int xLeft, int yTop, IntPtr hIcon, int cxWidth, int cyWidth, uint istepIfAniCur, IntPtr hbrFlickerFreeDraw, uint diFlags);

    [DllImport("user32.dll")]
    private static extern IntPtr GetDC(IntPtr hWnd);

    [DllImport("user32.dll")]
    private static extern int ReleaseDC(IntPtr hWnd, IntPtr hDC);

    [DllImport("gdi32.dll")]
    private static extern IntPtr CreateCompatibleDC(IntPtr hdc);

    [DllImport("gdi32.dll")]
    private static extern bool DeleteDC(IntPtr hdc);

    [DllImport("gdi32.dll")]
    private static extern IntPtr CreateDIBSection(IntPtr hdc, ref BITMAPINFO pbmi, uint usage, out IntPtr ppvBits, IntPtr hSection, uint offset);

    [DllImport("gdi32.dll")]
    private static extern IntPtr SelectObject(IntPtr hdc, IntPtr h);

    [DllImport("gdi32.dll")]
    private static extern bool DeleteObject(IntPtr ho);

    private static async Task SaveBgraPngAsync(string path, byte[] bgraStraight, uint width, uint height)
    {
        using var fs = File.Create(path);
        using var ras = fs.AsRandomAccessStream();
        var encoder = await BitmapEncoder.CreateAsync(BitmapEncoder.PngEncoderId, ras);
        encoder.SetPixelData(
            BitmapPixelFormat.Bgra8,
            BitmapAlphaMode.Straight,
            width,
            height,
            96.0,
            96.0,
            bgraStraight);
        await encoder.FlushAsync();
    }

    public static bool HasCustomIcon(string? darkPath, string? lightPath) =>
        (!string.IsNullOrWhiteSpace(darkPath) && File.Exists(darkPath)) ||
        (!string.IsNullOrWhiteSpace(lightPath) && File.Exists(lightPath));

    public static string? ResolveThemeIconPath(string? darkPath, string? lightPath, ElementTheme theme)
    {
        bool isLight = theme == ElementTheme.Light;
        string? preferred = isLight ? lightPath : darkPath;
        string? fallback = isLight ? darkPath : lightPath;
        if (!string.IsNullOrWhiteSpace(preferred) && File.Exists(preferred)) return preferred;
        if (!string.IsNullOrWhiteSpace(fallback) && File.Exists(fallback)) return fallback;
        return null;
    }

    public static UIElement CreateIconElement(string glyph, string? darkPath, string? lightPath, ElementTheme theme, double size = 16)
    {
        string? path = ResolveThemeIconPath(darkPath, lightPath, theme);
        if (path != null)
        {
            var bmp = new BitmapImage { UriSource = new Uri(path) };
            return new Image
            {
                Source = bmp,
                Width = size,
                Height = size,
                Stretch = Stretch.Uniform,
                HorizontalAlignment = HorizontalAlignment.Center,
                VerticalAlignment = VerticalAlignment.Center
            };
        }

        return new FontIcon
        {
            FontFamily = new FontFamily("Segoe Fluent Icons"),
            Glyph = string.IsNullOrEmpty(glyph) ? "\uE722" : glyph,
            FontSize = size,
            HorizontalAlignment = HorizontalAlignment.Center,
            VerticalAlignment = VerticalAlignment.Center
        };
    }
}
