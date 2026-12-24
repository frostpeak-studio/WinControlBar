using System.Buffers.Binary;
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
