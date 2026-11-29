// A window's input mask: which cells take the pointer, the window rectangles they become, and on
// X11 the window's input shape. The X11 tests open hidden 64 x 64 windows and read the shape back
// from the server; they skip when there is no display or no SHAPE 1.1.

#include "Platform/Window.h"
#include "Platform/WindowInputMask.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <tuple>
#include <vector>

#if defined(__linux__) && defined(GE_HAVE_XSHAPE)
#include <GLFW/glfw3.h>
#define GLFW_EXPOSE_NATIVE_X11
#include <GLFW/glfw3native.h>
#include <X11/extensions/shape.h>
#endif

using namespace GameEngine::Platform;

namespace
{
std::vector<WindowInputRect> Sorted(std::vector<WindowInputRect> rects)
{
    std::sort(rects.begin(), rects.end(), [](const WindowInputRect& a, const WindowInputRect& b)
              { return std::tie(a.Y, a.X, a.Height, a.Width) < std::tie(b.Y, b.X, b.Height, b.Width); });
    return rects;
}
} // namespace

TEST(WindowInputMask, AClearMaskCoversTheImageWithWholeCellsAndTakesNoPointer)
{
    const WindowInputMask mask = WindowInputMask::Clear(10, 7, 4);
    EXPECT_EQ(mask.Columns, 3u);
    EXPECT_EQ(mask.Rows, 2u);
    EXPECT_EQ(mask.Bits.size(), 2u);
    EXPECT_FALSE(mask.IsEmpty());
    for (double y = 0.5; y < 7.0; y += 1.0)
        for (double x = 0.5; x < 10.0; x += 1.0)
            EXPECT_FALSE(mask.TakesPointerAt(x, y, 10, 7)) << x << ", " << y;
    EXPECT_TRUE(BuildWindowInputRects(mask, 10, 7).empty());
}

TEST(WindowInputMask, ASetCellTakesThePointerOverEveryPixelItCoversAndNowhereElse)
{
    WindowInputMask mask = WindowInputMask::Clear(12, 8, 4);
    mask.Set(1, 0);
    EXPECT_TRUE(mask.IsSet(1, 0));
    EXPECT_TRUE(mask.TakesPointerAt(4.0, 0.0, 12, 8));
    EXPECT_TRUE(mask.TakesPointerAt(7.9, 3.9, 12, 8));
    EXPECT_FALSE(mask.TakesPointerAt(3.9, 0.0, 12, 8));
    EXPECT_FALSE(mask.TakesPointerAt(8.0, 0.0, 12, 8));
    EXPECT_FALSE(mask.TakesPointerAt(4.0, 4.0, 12, 8));
    // Outside the window, which a cursor polled while it is elsewhere reports.
    EXPECT_FALSE(mask.TakesPointerAt(5.0, -1.0, 12, 8));
    EXPECT_FALSE(mask.TakesPointerAt(-0.1, 1.0, 12, 8));
}

TEST(WindowInputMask, CellsMapOntoTheWindowByTheirShareOfTheImage)
{
    // A content scale of 2: the image is the framebuffer, the window is half its size.
    WindowInputMask mask = WindowInputMask::Clear(24, 16, 4);
    mask.Set(1, 0);
    EXPECT_TRUE(mask.TakesPointerAt(2.5, 1.0, 12, 8));
    EXPECT_FALSE(mask.TakesPointerAt(1.9, 1.0, 12, 8));
    EXPECT_FALSE(mask.TakesPointerAt(4.0, 1.0, 12, 8));
    EXPECT_EQ(BuildWindowInputRects(mask, 12, 8), (std::vector<WindowInputRect>{{2, 0, 2, 2}}));
}

TEST(WindowInputMask, EachRowsRunsBecomeRectanglesAndIdenticalRunsJoinDownwards)
{
    // 4 x 3 cells of 2 pixels: rows 0 and 1 set cells 1-2, row 2 sets cells 0 and 3.
    WindowInputMask mask = WindowInputMask::Clear(8, 6, 2);
    for (uint32_t row = 0; row < 2; ++row)
    {
        mask.Set(1, row);
        mask.Set(2, row);
    }
    mask.Set(0, 2);
    mask.Set(3, 2);
    EXPECT_EQ(Sorted(BuildWindowInputRects(mask, 8, 6)),
              (std::vector<WindowInputRect>{{2, 0, 4, 4}, {0, 4, 2, 2}, {6, 4, 2, 2}}));
}

TEST(WindowInputMask, ARunThatChangesWidthStartsANewRectangle)
{
    WindowInputMask mask = WindowInputMask::Clear(3, 2, 1);
    mask.Set(0, 0);
    mask.Set(1, 0);
    mask.Set(2, 0);
    mask.Set(0, 1);
    mask.Set(1, 1);
    EXPECT_EQ(Sorted(BuildWindowInputRects(mask, 3, 2)),
              (std::vector<WindowInputRect>{{0, 0, 3, 1}, {0, 1, 2, 1}}));
}

TEST(WindowInputMask, ARunAcrossAWordBoundaryOrToTheLastColumnStaysOneRectangle)
{
    WindowInputMask mask = WindowInputMask::Clear(70, 2, 1);
    for (uint32_t column = 30; column <= 40; ++column)
        mask.Set(column, 0);
    for (uint32_t column = 60; column < 70; ++column)
        mask.Set(column, 1);
    EXPECT_EQ(Sorted(BuildWindowInputRects(mask, 70, 2)),
              (std::vector<WindowInputRect>{{30, 0, 11, 1}, {60, 1, 10, 1}}));
}

TEST(WindowInputMask, TheLastColumnAndRowStopAtTheImageEdge)
{
    WindowInputMask mask = WindowInputMask::Clear(10, 10, 4);
    mask.Set(2, 2);
    EXPECT_EQ(BuildWindowInputRects(mask, 10, 10), (std::vector<WindowInputRect>{{8, 8, 2, 2}}));
}

TEST(WindowInputMask, RectangleEdgesRoundOutwardsUnderAFractionalScale)
{
    // Cell 1 covers image pixels 3-6, window 2.1-4.2 at a scale of 0.7: it takes pixels 2 to 4.
    WindowInputMask mask = WindowInputMask::Clear(10, 10, 3);
    mask.Set(1, 0);
    EXPECT_EQ(BuildWindowInputRects(mask, 7, 7), (std::vector<WindowInputRect>{{2, 0, 3, 3}}));
}

TEST(WindowInputMask, AnEmptyOrShortMaskGivesNoRectangles)
{
    EXPECT_TRUE(WindowInputMask{}.IsEmpty());
    EXPECT_TRUE(BuildWindowInputRects(WindowInputMask{}, 64, 64).empty());
    WindowInputMask shortMask = WindowInputMask::Clear(64, 64, 8);
    shortMask.Set(0, 0);
    shortMask.Bits.pop_back();
    EXPECT_TRUE(BuildWindowInputRects(shortMask, 64, 64).empty());
}

#if defined(__linux__) && defined(GE_HAVE_XSHAPE)
namespace
{
constexpr int kWindowSize = 64;

// A hidden window and its X11 handles, or a skip reason.
class WindowInputShape : public ::testing::Test
{
  protected:
    void SetUp() override
    {
        if (!GameEngine::Platform::Window::Initialize())
            GTEST_SKIP() << "no display";
        WindowDesc desc;
        desc.Title = "WindowInputMaskTests";
        desc.Width = kWindowSize;
        desc.Height = kWindowSize;
        desc.StartHidden = true;
        if (!m_Window.Create(desc))
            GTEST_SKIP() << "no window";
        m_Display = glfwGetX11Display();
        m_Handle = glfwGetX11Window(m_Window.GetGLFWHandle());
        int eventBase = 0;
        int errorBase = 0;
        int major = 0;
        int minor = 0;
        if (!XShapeQueryExtension(m_Display, &eventBase, &errorBase) || !XShapeQueryVersion(m_Display, &major, &minor) ||
            (major == 1 && minor < 1))
            GTEST_SKIP() << "the X server has no input shapes";
    }

    void TearDown() override { m_Window.Destroy(); }

    // The window's input shape as the server holds it.
    std::vector<XRectangle> InputShape()
    {
        XSync(m_Display, False);
        int count = 0;
        int ordering = 0;
        XRectangle* rects = XShapeGetRectangles(m_Display, m_Handle, ShapeInput, &count, &ordering);
        std::vector<XRectangle> shape(rects, rects + (rects ? count : 0));
        if (rects)
            XFree(rects);
        return shape;
    }

    // Every pixel of the window: in the input shape exactly when the mask takes the pointer there.
    void ExpectShapeFollows(const WindowInputMask& mask)
    {
        const std::vector<XRectangle> shape = InputShape();
        int mismatches = 0;
        for (int y = 0; y < kWindowSize; ++y)
        {
            for (int x = 0; x < kWindowSize; ++x)
            {
                const bool inShape = std::any_of(shape.begin(), shape.end(), [x, y](const XRectangle& r)
                                                 { return x >= r.x && y >= r.y && x < r.x + r.width && y < r.y + r.height; });
                if (inShape != mask.TakesPointerAt(x + 0.5, y + 0.5, kWindowSize, kWindowSize) && mismatches++ < 5)
                    ADD_FAILURE() << "pixel " << x << ", " << y << (inShape ? " is" : " is not") << " in the input shape";
            }
        }
    }

    // Two blocks of cells, one of them across two rows.
    static WindowInputMask TwoBlocks()
    {
        WindowInputMask mask = WindowInputMask::Clear(kWindowSize, kWindowSize, 8);
        mask.Set(2, 1);
        mask.Set(3, 1);
        mask.Set(2, 2);
        mask.Set(3, 2);
        mask.Set(6, 6);
        return mask;
    }

    GameEngine::Platform::Window m_Window; // X11 names its window id Window too
    Display* m_Display = nullptr;
    ::Window m_Handle = 0;
};
} // namespace

TEST_F(WindowInputShape, TheMaskBecomesTheWindowsInputShape)
{
    const WindowInputMask mask = TwoBlocks();
    m_Window.SetInputMask(mask);
    ExpectShapeFollows(mask);
}

TEST_F(WindowInputShape, AMaskWithNoSetCellLetsThePointerThroughEverywhere)
{
    m_Window.SetInputMask(WindowInputMask::Clear(kWindowSize, kWindowSize, 8));
    EXPECT_TRUE(InputShape().empty());
}

TEST_F(WindowInputShape, AnEmptyMaskGivesTheWholeWindowBackThePointer)
{
    m_Window.SetInputMask(TwoBlocks());
    m_Window.SetInputMask({});
    const std::vector<XRectangle> shape = InputShape();
    ASSERT_EQ(shape.size(), 1u);
    EXPECT_EQ(shape[0].x, 0);
    EXPECT_EQ(shape[0].y, 0);
    EXPECT_EQ(shape[0].width, kWindowSize);
    EXPECT_EQ(shape[0].height, kWindowSize);
}

TEST_F(WindowInputShape, PassthroughEmptiesTheShapeAndTurningItOffBringsTheMaskBack)
{
    const WindowInputMask mask = TwoBlocks();
    m_Window.SetInputMask(mask);
    m_Window.SetMousePassthrough(true);
    EXPECT_TRUE(m_Window.IsMousePassthrough());
    EXPECT_TRUE(InputShape().empty());
    m_Window.SetMousePassthrough(false);
    EXPECT_FALSE(m_Window.IsMousePassthrough());
    ExpectShapeFollows(mask);
}
#endif
