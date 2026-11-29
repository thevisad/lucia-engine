#pragma once

#include <cstdint>
#include <vector>

namespace GameEngine::Platform
{

/// Where a window takes the pointer: a grid of cells over an image of the window's content (the
/// frame presented to it), one bit per cell. A set cell takes clicks and the cursor; over a clear
/// cell they pass to whatever is beneath the window.
struct WindowInputMask
{
    /// The image the grid covers, in its pixels. Cells map onto the window by their share of this
    /// size, so a mask stays right under a content scale and while the window resizes.
    uint32_t ImageWidth = 0;
    uint32_t ImageHeight = 0;
    /// The square of image pixels one cell covers; the last column and row may be cut short.
    uint32_t CellSize = 1;
    uint32_t Columns = 0;
    uint32_t Rows = 0;
    /// Rows * WordsPerRow(Columns) words. Cell (column, row) is bit column % 32 of word
    /// row * WordsPerRow(Columns) + column / 32.
    std::vector<uint32_t> Bits;

    static constexpr uint32_t WordsPerRow(uint32_t columns) { return (columns + 31u) / 32u; }
    /// The cells across or down that cover `pixels` image pixels.
    static constexpr uint32_t CellsCovering(uint32_t pixels, uint32_t cellSize)
    {
        return cellSize == 0 ? 0 : (pixels + cellSize - 1) / cellSize;
    }

    /// A grid of clear cells over an `imageWidth` x `imageHeight` image.
    static WindowInputMask Clear(uint32_t imageWidth, uint32_t imageHeight, uint32_t cellSize);

    /// True for a mask with no cells, which gives the pointer back the whole window.
    bool IsEmpty() const { return Columns == 0 || Rows == 0; }
    bool IsSet(uint32_t column, uint32_t row) const;
    void Set(uint32_t column, uint32_t row);
    /// True when a point of a `windowWidth` x `windowHeight` window, in its coordinates, lies on a
    /// set cell. A point outside the window lies on none.
    bool TakesPointerAt(double windowX, double windowY, int windowWidth, int windowHeight) const;

    bool operator==(const WindowInputMask&) const = default;
};

/// A rectangle in window coordinates.
struct WindowInputRect
{
    int X = 0;
    int Y = 0;
    int Width = 0;
    int Height = 0;

    bool operator==(const WindowInputRect&) const = default;
};

/// The set cells of `mask` as rectangles in the coordinates of a `windowWidth` x `windowHeight`
/// window: each row's runs of set cells, a run joined to the identical run of the rows above it.
/// Edges round outwards, so a rectangle never leaves out a pixel its cells cover.
std::vector<WindowInputRect> BuildWindowInputRects(const WindowInputMask& mask, int windowWidth,
                                                   int windowHeight);

} // namespace GameEngine::Platform
