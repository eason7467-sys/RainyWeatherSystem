#pragma once
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

// Native grayscale implementation. Design references are listed in ThirdPartyNotices.md.
namespace PuddleMask
{
struct Image
{
    int Width = 2048, Height = 2048;
    double MinX = -1000, MinY = -1000, SizeX = 2000, SizeY = 2000;
    std::vector<uint8_t> Pixels;

    bool Valid() const
    {
        return Width > 0 && Height > 0 && Width <= 4096 && Height <= 4096
            && std::isfinite(MinX) && std::isfinite(MinY) && std::isfinite(SizeX) && std::isfinite(SizeY)
            && SizeX > 0 && SizeY > 0 && Pixels.size() == size_t(Width) * Height;
    }
    bool Contains(double x, double y) const
    {
        return x >= MinX && y >= MinY && x < MinX + SizeX && y < MinY + SizeY;
    }
    bool Same(const Image& other) const
    {
        return Width == other.Width && Height == other.Height && MinX == other.MinX
            && MinY == other.MinY && SizeX == other.SizeX && SizeY == other.SizeY && Pixels == other.Pixels;
    }
};

struct Rect
{
    int MinX = 4096, MinY = 4096, MaxX = -1, MaxY = -1;
    bool Empty() const { return MaxX < MinX || MaxY < MinY; }
    void Add(int x, int y)
    {
        MinX = std::min(MinX, x); MinY = std::min(MinY, y);
        MaxX = std::max(MaxX, x); MaxY = std::max(MaxY, y);
    }
    void Add(const Rect& other)
    {
        if (!other.Empty()) { Add(other.MinX, other.MinY); Add(other.MaxX, other.MaxY); }
    }
};

inline Rect Stamp(Image& image, double x, double y, double radius, float strength, float softness, float value)
{
    Rect dirty;
    if (!image.Valid() || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(radius) || radius <= 0)
        return dirty;
    strength = std::clamp(strength, 0.f, 1.f);
    softness = std::clamp(softness, 0.f, 1.f);
    value = std::clamp(value, 0.f, 1.f);
    const int left = std::max(0, int(std::floor((x - radius - image.MinX) / image.SizeX * image.Width)));
    const int right = std::min(image.Width - 1, int(std::ceil((x + radius - image.MinX) / image.SizeX * image.Width)));
    const int bottom = std::max(0, int(std::floor((y - radius - image.MinY) / image.SizeY * image.Height)));
    const int top = std::min(image.Height - 1, int(std::ceil((y + radius - image.MinY) / image.SizeY * image.Height)));
    for (int row = bottom; row <= top; ++row)
    {
        const double dy = image.MinY + (row + .5) * image.SizeY / image.Height - y;
        for (int col = left; col <= right; ++col)
        {
            const double dx = image.MinX + (col + .5) * image.SizeX / image.Width - x;
            const double distance = std::sqrt(dx * dx + dy * dy) / radius;
            if (distance > 1) continue;
            float weight = 1;
            if (softness > 0)
            {
                const float t = std::clamp(float((1 - distance) / softness), 0.f, 1.f);
                weight = t * t * (3 - 2 * t);
            }
            auto& pixel = image.Pixels[size_t(row) * image.Width + col];
            const auto next = uint8_t(std::clamp(std::lround(pixel + (value * 255 - pixel) * strength * weight), 0L, 255L));
            if (next != pixel) { pixel = next; dirty.Add(col, row); }
        }
    }
    return dirty;
}

inline Rect Stroke(Image& image, double x0, double y0, double x1, double y1, double radius,
                   float strength, float softness, float value)
{
    Rect dirty;
    const double distance = std::hypot(x1 - x0, y1 - y0);
    const double spacing = std::max(.01, std::max(radius * .15, std::min(image.SizeX / image.Width, image.SizeY / image.Height) * .5));
    const int steps = std::max(1, int(std::ceil(distance / spacing)));
    for (int i = 1; i <= steps; ++i)
    {
        const double t = double(i) / steps;
        dirty.Add(Stamp(image, x0 + (x1 - x0) * t, y0 + (y1 - y0) * t, radius, strength, softness, value));
    }
    return dirty;
}

inline bool Flood(Image& image, int seedX, int seedY, uint8_t value, uint8_t tolerance, const std::atomic_bool* cancel = nullptr, const std::vector<uint8_t>* domain = nullptr)
{
    if (!image.Valid() || seedX < 0 || seedY < 0 || seedX >= image.Width || seedY >= image.Height) return false;
    const auto source = image.Pixels;
    const int seedValue = source[size_t(seedY) * image.Width + seedX];
    std::vector<uint8_t> visited(source.size(), 0);
    std::vector<int> stack{seedY * image.Width + seedX};
    if(domain && domain->size()!=source.size())return false;
    auto match = [&](int index) { return !visited[index] && (!domain || (*domain)[index]) && std::abs(int(source[index]) - seedValue) <= tolerance; };
    bool changed = false;
    while (!stack.empty())
    {
        if (cancel && cancel->load()) return false;
        const int index = stack.back(); stack.pop_back();
        if (!match(index)) continue;
        const int row = index / image.Width;
        int left = index % image.Width, right = left;
        while (left > 0 && match(row * image.Width + left - 1)) --left;
        while (right + 1 < image.Width && match(row * image.Width + right + 1)) ++right;
        for (int col = left; col <= right; ++col)
        {
            const int at = row * image.Width + col;
            visited[at] = 1;
            changed |= image.Pixels[at] != value;
            image.Pixels[at] = value;
        }
        for (int nextRow : {row - 1, row + 1})
        {
            if (nextRow < 0 || nextRow >= image.Height) continue;
            bool run = false;
            for (int col = left; col <= right; ++col)
            {
                const bool allowed = match(nextRow * image.Width + col);
                if (allowed && !run) stack.push_back(nextRow * image.Width + col);
                run = allowed;
            }
        }
    }
    return changed;
}

inline float Sample(const Image& image, double x, double y)
{
    if (!image.Valid() || !image.Contains(x, y)) return 0;
    const double px = (x - image.MinX) / image.SizeX * image.Width - .5;
    const double py = (y - image.MinY) / image.SizeY * image.Height - .5;
    const int x0 = int(std::floor(px)), y0 = int(std::floor(py));
    const float fx = float(px - x0), fy = float(py - y0);
    auto pixel = [&](int xx, int yy) { return float(image.Pixels[size_t(std::clamp(yy, 0, image.Height - 1)) * image.Width + std::clamp(xx, 0, image.Width - 1)]); };
    const float first = pixel(x0, y0) * (1 - fx) + pixel(x0 + 1, y0) * fx;
    const float second = pixel(x0, y0 + 1) * (1 - fx) + pixel(x0 + 1, y0 + 1) * fx;
    return first * (1 - fy) + second * fy;
}

inline Image Reproject(const Image& source, int resolution, double minX, double minY, double sizeX, double sizeY)
{
    Image output;
    output.Width = output.Height = resolution;
    output.MinX = minX; output.MinY = minY; output.SizeX = sizeX; output.SizeY = sizeY;
    if (resolution <= 0 || resolution > 4096 || !std::isfinite(sizeX) || !std::isfinite(sizeY) || sizeX <= 0 || sizeY <= 0) return output;
    output.Pixels.resize(size_t(resolution) * resolution);
    for (int y = 0; y < resolution; ++y)
        for (int x = 0; x < resolution; ++x)
            output.Pixels[size_t(y) * resolution + x] = uint8_t(std::clamp(std::lround(Sample(source, minX + (x + .5) * sizeX / resolution, minY + (y + .5) * sizeY / resolution)), 0L, 255L));
    return output;
}

struct Snapshot
{
    Image Meta;
    std::vector<uint8_t> Data;
    bool Rle = false;
    explicit Snapshot(const Image& image) : Meta(image)
    {
        Meta.Pixels.clear();
        Meta.Pixels.shrink_to_fit();
        for (size_t i = 0; i < image.Pixels.size();)
        {
            size_t end = i + 1;
            while (end < image.Pixels.size() && image.Pixels[end] == image.Pixels[i] && end - i < 65535) ++end;
            const auto count = uint16_t(end - i);
            Data.push_back(uint8_t(count)); Data.push_back(uint8_t(count >> 8)); Data.push_back(image.Pixels[i]);
            i = end;
        }
        Rle = Data.size() < image.Pixels.size();
        if (!Rle) Data = image.Pixels;
    }
    Image Restore() const
    {
        Image image = Meta;
        if (!Rle) image.Pixels = Data;
        else for (size_t i = 0; i + 2 < Data.size(); i += 3)
            image.Pixels.insert(image.Pixels.end(), size_t(Data[i]) | (size_t(Data[i + 1]) << 8), Data[i + 2]);
        return image;
    }
};

class History
{
    struct Action { Snapshot Before, After; size_t Bytes() const { return Before.Data.size() + After.Data.size(); } };
    std::vector<Action> Actions;
    size_t Cursor = 0, Bytes = 0;
public:
    size_t Limit = 128 * 1024 * 1024;
    size_t MaxActions = 50;
    void Clear() { Actions.clear(); Cursor = Bytes = 0; }
    bool Commit(const Image& before, const Image& after)
    {
        if (before.Same(after)) return false;
        while (Actions.size() > Cursor) { Bytes -= Actions.back().Bytes(); Actions.pop_back(); }
        Actions.push_back({Snapshot(before), Snapshot(after)});
        Bytes += Actions.back().Bytes(); Cursor = Actions.size();
        while (!Actions.empty() && (Actions.size() > MaxActions || Bytes > Limit))
        {
            Bytes -= Actions.front().Bytes(); Actions.erase(Actions.begin()); --Cursor;
        }
        return true;
    }
    bool Undo(Image& image) { if (!Cursor) return false; image = Actions[--Cursor].Before.Restore(); return true; }
    bool Redo(Image& image) { if (Cursor == Actions.size()) return false; image = Actions[Cursor++].After.Restore(); return true; }
    size_t UndoCount() const { return Cursor; }
    size_t RedoCount() const { return Actions.size() - Cursor; }
    size_t MemoryBytes() const { return Bytes; }
};
}
