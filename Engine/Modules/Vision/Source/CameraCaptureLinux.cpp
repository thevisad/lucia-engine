// Cameras on Linux, through Video4Linux: memory-mapped frames, YUYV as it is or Motion-JPEG decoded.
#include "CameraCapture.h"

#include "Image/Decode.h"

#include <fcntl.h>
#include <linux/videodev2.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <format>
#include <string_view>

namespace GameEngine::Vision
{

namespace
{
constexpr std::uint32_t kWidth = 640;
constexpr std::uint32_t kHeight = 480;
constexpr std::uint32_t kBuffers = 3;
constexpr int kWaitMilliseconds = 200;
// A camera that gives no frame for this many waits is lost.
constexpr int kLostWaits = 25;

int Control(int device, unsigned long request, void* argument)
{
    int result = 0;
    do
        result = ioctl(device, request, argument);
    while (result < 0 && errno == EINTR);
    return result;
}

bool IsCamera(int device, std::string& name)
{
    v4l2_capability capability{};
    if (Control(device, VIDIOC_QUERYCAP, &capability) < 0)
        return false;
    const std::uint32_t can =
        (capability.capabilities & V4L2_CAP_DEVICE_CAPS) != 0 ? capability.device_caps : capability.capabilities;
    if ((can & V4L2_CAP_VIDEO_CAPTURE) == 0 || (can & V4L2_CAP_STREAMING) == 0)
        return false;
    name = reinterpret_cast<const char*>(capability.card);
    return true;
}

bool Offers(int device, std::uint32_t format)
{
    v4l2_fmtdesc description{};
    description.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    while (Control(device, VIDIOC_ENUM_FMT, &description) == 0)
    {
        if (description.pixelformat == format)
            return true;
        ++description.index;
    }
    return false;
}

std::uint8_t Byte(std::int32_t value)
{
    return static_cast<std::uint8_t>(std::clamp(value, 0, 255));
}

// BT.601, the range video cameras send: Y 16 to 235.
void FromYuyv(const std::uint8_t* frame, std::uint32_t stride, Image::Image8& picture)
{
    for (std::uint32_t row = 0; row < picture.Height; ++row)
    {
        const std::uint8_t* from = frame + static_cast<std::size_t>(row) * stride;
        std::uint8_t* to = picture.Pixels.data() + static_cast<std::size_t>(row) * picture.Width * 3u;
        for (std::uint32_t column = 0; column + 1 < picture.Width; column += 2, from += 4, to += 6)
        {
            const std::int32_t u = from[1] - 128;
            const std::int32_t v = from[3] - 128;
            const std::int32_t red = 409 * v + 128;
            const std::int32_t green = -100 * u - 208 * v + 128;
            const std::int32_t blue = 516 * u + 128;
            for (int pixel = 0; pixel < 2; ++pixel)
            {
                const std::int32_t y = 298 * (from[pixel * 2] - 16);
                to[pixel * 3] = Byte((y + red) >> 8);
                to[pixel * 3 + 1] = Byte((y + green) >> 8);
                to[pixel * 3 + 2] = Byte((y + blue) >> 8);
            }
        }
    }
}
} // namespace

struct CameraCapture::Device
{
    int file = -1;
    std::string name;
    std::uint32_t format = 0;
    std::uint32_t stride = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::pair<void*, std::size_t>> buffers;
    bool streaming = false;
    int waits = 0;

    ~Device()
    {
        if (streaming)
        {
            int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
            Control(file, VIDIOC_STREAMOFF, &type);
        }
        for (const auto& [start, length] : buffers)
            munmap(start, length);
        if (file >= 0)
            close(file);
    }

    bool ChooseFormat(std::string& error)
    {
        // YUYV is already pixels; Motion-JPEG is decoded for every picture looked at.
        for (const std::uint32_t wanted : {V4L2_PIX_FMT_YUYV, V4L2_PIX_FMT_MJPEG})
        {
            if (!Offers(file, wanted))
                continue;
            v4l2_format chosen{};
            chosen.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
            chosen.fmt.pix.width = kWidth;
            chosen.fmt.pix.height = kHeight;
            chosen.fmt.pix.pixelformat = wanted;
            chosen.fmt.pix.field = V4L2_FIELD_ANY;
            if (Control(file, VIDIOC_S_FMT, &chosen) < 0)
            {
                error = std::format("the camera '{}' could not be set up ({})", name,
                                    errno == EBUSY ? "another program is using it" : std::strerror(errno));
                return false;
            }
            if (chosen.fmt.pix.pixelformat != wanted)
                continue;
            format = wanted;
            width = chosen.fmt.pix.width;
            height = chosen.fmt.pix.height;
            stride = std::max(chosen.fmt.pix.bytesperline, chosen.fmt.pix.width * 2u);
            return true;
        }
        error = std::format("the camera '{}' has neither YUYV nor Motion-JPEG pictures", name);
        return false;
    }

    // The slowest rate there is of at least picturesPerSecond: a camera that runs slower costs less, and sees better in
    // the dark.
    void ChooseRate(float picturesPerSecond)
    {
        v4l2_frmivalenum interval{};
        interval.pixel_format = format;
        interval.width = width;
        interval.height = height;
        v4l2_fract best{0, 0};
        for (; Control(file, VIDIOC_ENUM_FRAMEINTERVALS, &interval) == 0; ++interval.index)
        {
            if (interval.type != V4L2_FRMIVAL_TYPE_DISCRETE || interval.discrete.numerator == 0)
                continue;
            const float rate = static_cast<float>(interval.discrete.denominator) / static_cast<float>(interval.discrete.numerator);
            const float bestRate = best.numerator == 0 ? 0.0f : static_cast<float>(best.denominator) / static_cast<float>(best.numerator);
            if (rate + 0.01f >= picturesPerSecond && (bestRate == 0.0f || rate < bestRate))
                best = interval.discrete;
        }
        if (best.numerator == 0)
            return;
        v4l2_streamparm parameters{};
        parameters.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        parameters.parm.capture.timeperframe = best;
        Control(file, VIDIOC_S_PARM, &parameters);
    }

    bool Start(std::string& error)
    {
        v4l2_requestbuffers request{};
        request.count = kBuffers;
        request.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        request.memory = V4L2_MEMORY_MMAP;
        if (Control(file, VIDIOC_REQBUFS, &request) < 0 || request.count == 0)
        {
            error = std::format("the camera '{}' gave no buffers ({})", name,
                                errno == EBUSY ? "another program is using it" : std::strerror(errno));
            return false;
        }
        for (std::uint32_t index = 0; index < request.count; ++index)
        {
            v4l2_buffer buffer{};
            buffer.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
            buffer.memory = V4L2_MEMORY_MMAP;
            buffer.index = index;
            if (Control(file, VIDIOC_QUERYBUF, &buffer) < 0)
                break;
            void* start = mmap(nullptr, buffer.length, PROT_READ | PROT_WRITE, MAP_SHARED, file, buffer.m.offset);
            if (start == MAP_FAILED)
                break;
            buffers.emplace_back(start, buffer.length);
            if (Control(file, VIDIOC_QBUF, &buffer) < 0)
                break;
        }
        int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        if (buffers.size() != request.count || Control(file, VIDIOC_STREAMON, &type) < 0)
        {
            error = std::format("the camera '{}' did not start ({})", name, std::strerror(errno));
            return false;
        }
        streaming = true;
        return true;
    }

    bool Read(const v4l2_buffer& buffer, Image::Image8& picture) const
    {
        const auto* frame = static_cast<const std::uint8_t*>(buffers[buffer.index].first);
        if (format == V4L2_PIX_FMT_YUYV)
        {
            if (buffer.bytesused < static_cast<std::size_t>(stride) * height)
                return false;
            picture.Width = width;
            picture.Height = height;
            picture.Channels = 3;
            picture.Valid = true;
            picture.Pixels.resize(static_cast<std::size_t>(width) * height * 3u);
            FromYuyv(frame, stride, picture);
            return true;
        }
        picture = Image::Decode8({frame, buffer.bytesused}, "camera", Image::DecodeChannels::Rgb);
        return picture.Valid;
    }
};

std::vector<CameraInfo> ListCameras()
{
    std::vector<CameraInfo> cameras;
    for (int number = 0; number < 64; ++number)
    {
        const std::string path = std::format("/dev/video{}", number);
        const int file = open(path.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
        if (file < 0)
            continue;
        std::string name;
        // A camera's second device node carries its metadata, and has no pictures.
        if (IsCamera(file, name) && (Offers(file, V4L2_PIX_FMT_YUYV) || Offers(file, V4L2_PIX_FMT_MJPEG)))
            cameras.push_back({path, name});
        close(file);
    }
    return cameras;
}

CameraCapture::CameraCapture() : m_Device(std::make_unique<Device>())
{
}

CameraCapture::~CameraCapture() = default;

std::unique_ptr<CameraCapture> CameraCapture::Open(const std::string& id, float picturesPerSecond, std::string& error)
{
    std::string path = id;
    if (path.empty())
    {
        const std::vector<CameraInfo> cameras = ListCameras();
        if (cameras.empty())
        {
            error = "there is no camera";
            return nullptr;
        }
        path = cameras.front().id;
    }
    std::unique_ptr<CameraCapture> capture(new CameraCapture());
    Device& device = *capture->m_Device;
    device.file = open(path.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (device.file < 0)
    {
        error = std::format("the camera {} cannot be opened ({})", path, std::strerror(errno));
        return nullptr;
    }
    if (!IsCamera(device.file, device.name))
    {
        error = std::format("{} is not a camera", path);
        return nullptr;
    }
    if (!device.ChooseFormat(error))
        return nullptr;
    device.ChooseRate(picturesPerSecond);
    if (!device.Start(error))
        return nullptr;
    return capture;
}

CameraCapture::Result CameraCapture::Next(bool wanted, Image::Image8& picture, std::string& error)
{
    Device& device = *m_Device;
    pollfd waiting{device.file, POLLIN, 0};
    const int ready = poll(&waiting, 1, kWaitMilliseconds);
    if (ready > 0 && (waiting.revents & POLLIN) != 0)
    {
        v4l2_buffer buffer{};
        buffer.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        buffer.memory = V4L2_MEMORY_MMAP;
        if (Control(device.file, VIDIOC_DQBUF, &buffer) < 0)
        {
            if (errno == EAGAIN)
                return Result::Nothing;
            error = std::format("the camera '{}' stopped ({})", device.name, std::strerror(errno));
            return Result::Lost;
        }
        device.waits = 0;
        const bool good = wanted && (buffer.flags & V4L2_BUF_FLAG_ERROR) == 0 && buffer.index < device.buffers.size() &&
                          device.Read(buffer, picture);
        Control(device.file, VIDIOC_QBUF, &buffer);
        return good ? Result::Frame : Result::Nothing;
    }
    if (ready > 0 || ++device.waits > kLostWaits)
    {
        error = std::format("the camera '{}' {}", device.name, ready > 0 ? "was unplugged" : "gives no pictures");
        return Result::Lost;
    }
    return Result::Nothing;
}

const std::string& CameraCapture::Name() const
{
    return m_Device->name;
}

} // namespace GameEngine::Vision
