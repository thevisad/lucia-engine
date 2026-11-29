#include "Platform/WindowInputMask.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>

namespace GameEngine::Platform
{

WindowInputMask WindowInputMask::Clear(uint32_t imageWidth, uint32_t imageHeight, uint32_t cellSize)
{
    WindowInputMask mask;
    if (imageWidth == 0 || imageHeight == 0 || cellSize == 0)
        return mask;
    mask.ImageWidth = imageWidth;
    mask.ImageHeight = imageHeight;
    mask.CellSize = cellSize;
    mask.Columns = CellsCovering(imageWidth, cellSize);
    mask.Rows = CellsCovering(imageHeight, cellSize);
    mask.Bits.assign(static_cast<size_t>(mask.Rows) * WordsPerRow(mask.Columns), 0u);
    return mask;
}

bool WindowInputMask::IsSet(uint32_t column, uint32_t row) const
{
    if (column >= Columns || row >= Rows)
        return false;
    const size_t word = static_cast<size_t>(row) * WordsPerRow(Columns) + column / 32u;
    return word < Bits.size() && ((Bits[word] >> (column % 32u)) & 1u) != 0;
}

void WindowInputMask::Set(uint32_t column, uint32_t row)
{
    if (column >= Columns || row >= Rows)
        return;
    const size_t word = static_cast<size_t>(row) * WordsPerRow(Columns) + column / 32u;
    if (word < Bits.size())
        Bits[word] |= 1u << (column % 32u);
}

bool WindowInputMask::TakesPointerAt(double windowX, double windowY, int windowWidth, int windowHeight) const
{
    if (IsEmpty() || CellSize == 0 || windowWidth <= 0 || windowHeight <= 0)
        return false;
    if (!(windowX >= 0.0 && windowY >= 0.0 && windowX < windowWidth && windowY < windowHeight))
        return false;
    const double imageX = windowX * ImageWidth / windowWidth;
    const double imageY = windowY * ImageHeight / windowHeight;
    return IsSet(static_cast<uint32_t>(imageX) / CellSize, static_cast<uint32_t>(imageY) / CellSize);
}

namespace
{
// Cells [First, End) of a row, set, and the first row of the identical runs above it.
struct Run
{
    uint32_t First = 0;
    uint32_t End = 0;
    uint32_t FirstRow = 0;
};

// Appends the runs of set cells of `row`, scanning a word at a time: an overlay window is mostly
// clear, and a full-screen one has half a million cells.
void AppendRowRuns(const WindowInputMask& mask, uint32_t row, std::vector<Run>& out)
{
    const uint32_t* bits = mask.Bits.data() + static_cast<size_t>(row) * WindowInputMask::WordsPerRow(mask.Columns);
    uint32_t column = 0;
    while (column < mask.Columns)
    {
        const uint32_t clearRest = bits[column / 32u] >> (column % 32u);
        if (clearRest == 0)
        {
            column = (column / 32u + 1u) * 32u;
            continue;
        }
        column += static_cast<uint32_t>(std::countr_zero(clearRest));
        if (column >= mask.Columns)
            break;
        const uint32_t first = column;
        for (;;)
        {
            const uint32_t leftInWord = 32u - column % 32u;
            const uint32_t ones = static_cast<uint32_t>(std::countr_one(bits[column / 32u] >> (column % 32u)));
            column += std::min(ones, leftInWord);
            if (ones < leftInWord || column >= mask.Columns)
                break;
        }
        out.push_back({first, std::min(column, mask.Columns), row});
    }
}

// The window rectangle of cells [run.First, run.End) x [run.FirstRow, endRow), edges rounded out.
WindowInputRect ToWindowRect(const WindowInputMask& mask, const Run& run, uint32_t endRow, int windowWidth,
                             int windowHeight)
{
    const auto edge = [&mask](uint32_t cell, uint32_t imageSize)
    { return static_cast<double>(std::min<uint64_t>(static_cast<uint64_t>(cell) * mask.CellSize, imageSize)); };
    const double scaleX = static_cast<double>(windowWidth) / mask.ImageWidth;
    const double scaleY = static_cast<double>(windowHeight) / mask.ImageHeight;
    const int left = static_cast<int>(std::floor(edge(run.First, mask.ImageWidth) * scaleX));
    const int top = static_cast<int>(std::floor(edge(run.FirstRow, mask.ImageHeight) * scaleY));
    const int right = std::min(windowWidth, static_cast<int>(std::ceil(edge(run.End, mask.ImageWidth) * scaleX)));
    const int bottom = std::min(windowHeight, static_cast<int>(std::ceil(edge(endRow, mask.ImageHeight) * scaleY)));
    return {left, top, right - left, bottom - top};
}
} // namespace

std::vector<WindowInputRect> BuildWindowInputRects(const WindowInputMask& mask, int windowWidth, int windowHeight)
{
    std::vector<WindowInputRect> rects;
    if (mask.IsEmpty() || mask.CellSize == 0 || mask.ImageWidth == 0 || mask.ImageHeight == 0 || windowWidth <= 0 ||
        windowHeight <= 0)
        return rects;
    if (mask.Bits.size() < static_cast<size_t>(mask.Rows) * WindowInputMask::WordsPerRow(mask.Columns))
        return rects;

    // Both lists are in column order; runs of one row never overlap.
    std::vector<Run> open;
    std::vector<Run> current;
    for (uint32_t row = 0; row <= mask.Rows; ++row)
    {
        current.clear();
        if (row < mask.Rows)
            AppendRowRuns(mask, row, current);
        size_t candidate = 0;
        for (const Run& run : open)
        {
            while (candidate < current.size() && current[candidate].First < run.First)
                ++candidate;
            if (candidate < current.size() && current[candidate].First == run.First &&
                current[candidate].End == run.End)
                current[candidate].FirstRow = run.FirstRow;
            else
                rects.push_back(ToWindowRect(mask, run, row, windowWidth, windowHeight));
        }
        open.swap(current);
    }
    return rects;
}

} // namespace GameEngine::Platform
