// Cameras on Windows, through Media Foundation: a source reader that turns what the camera sends into RGB32.
#include "CameraCapture.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>
#include <wrl/implements.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <format>
#include <mutex>

namespace GameEngine::Vision
{

namespace
{
using Microsoft::WRL::ComPtr;

constexpr UINT32 kWidth = 640;
constexpr UINT32 kHeight = 480;
constexpr std::chrono::milliseconds kWait{200};
// A camera that gives no frame for this many waits is lost.
constexpr int kLostWaits = 25;
constexpr DWORD kVideo = static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM);

std::string Utf8(const wchar_t* text)
{
    if (text == nullptr)
        return {};
    const int length = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    std::string utf8(static_cast<std::size_t>(std::max(length, 1) - 1), '\0');
    if (length > 1)
        WideCharToMultiByte(CP_UTF8, 0, text, -1, utf8.data(), length, nullptr, nullptr);
    return utf8;
}

std::string Why(HRESULT result)
{
    if (result == E_ACCESSDENIED)
        return "it may not be used: Windows Settings, Privacy & security, Camera";
    // What Media Foundation says of a camera another program streams from.
    if (result == MF_E_HW_MFT_FAILED_START_STREAMING || result == MF_E_VIDEO_RECORDING_DEVICE_PREEMPTED || result == HRESULT_FROM_WIN32(ERROR_SHARING_VIOLATION))
        return "another program is using it";
    if (result == MF_E_VIDEO_RECORDING_DEVICE_INVALIDATED || result == MF_E_SHUTDOWN)
        return "it was unplugged";
    return std::format("error {:08x}", static_cast<unsigned>(result));
}

// Media Foundation and COM for as long as it lives, on whatever thread.
struct Foundation
{
    CO_MTA_USAGE_COOKIE cookie = nullptr;
    bool started = false;

    Foundation()
    {
        CoIncrementMTAUsage(&cookie);
        started = SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE));
    }
    ~Foundation()
    {
        if (started)
            MFShutdown();
        if (cookie != nullptr)
            CoDecrementMTAUsage(cookie);
    }
    Foundation(const Foundation&) = delete;
    Foundation& operator=(const Foundation&) = delete;
};

std::string Text(IMFActivate* activate, const GUID& key)
{
    wchar_t* text = nullptr;
    UINT32 length = 0;
    if (FAILED(activate->GetAllocatedString(key, &text, &length)))
        return {};
    std::string utf8 = Utf8(text);
    CoTaskMemFree(text);
    return utf8;
}

std::vector<ComPtr<IMFActivate>> Activates()
{
    std::vector<ComPtr<IMFActivate>> found;
    ComPtr<IMFAttributes> wanted;
    IMFActivate** devices = nullptr;
    UINT32 count = 0;
    if (FAILED(MFCreateAttributes(&wanted, 1)) ||
        FAILED(wanted->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID)) ||
        FAILED(MFEnumDeviceSources(wanted.Get(), &devices, &count)))
        return found;
    for (UINT32 index = 0; index < count; ++index)
    {
        found.emplace_back(devices[index]);
        devices[index]->Release();
    }
    CoTaskMemFree(devices);
    return found;
}

// The format nearest 640 by 480, and of those the slowest rate of at least picturesPerSecond, pixels rather than Motion-JPEG.
void ChooseFormat(IMFMediaSource* source, float picturesPerSecond)
{
    ComPtr<IMFPresentationDescriptor> presentation;
    ComPtr<IMFStreamDescriptor> stream;
    ComPtr<IMFMediaTypeHandler> handler;
    BOOL selected = FALSE;
    DWORD count = 0;
    if (FAILED(source->CreatePresentationDescriptor(&presentation)) || FAILED(presentation->GetStreamDescriptorByIndex(0, &selected, &stream)) ||
        FAILED(stream->GetMediaTypeHandler(&handler)) || FAILED(handler->GetMediaTypeCount(&count)))
        return;
    ComPtr<IMFMediaType> best;
    double bestCost = 0.0;
    for (DWORD index = 0; index < count; ++index)
    {
        ComPtr<IMFMediaType> type;
        GUID major{}, format{};
        UINT32 width = 0, height = 0, numerator = 0, denominator = 0;
        if (FAILED(handler->GetMediaTypeByIndex(index, &type)) || FAILED(type->GetGUID(MF_MT_MAJOR_TYPE, &major)) || major != MFMediaType_Video ||
            FAILED(type->GetGUID(MF_MT_SUBTYPE, &format)) || FAILED(MFGetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, &width, &height)) ||
            FAILED(MFGetAttributeRatio(type.Get(), MF_MT_FRAME_RATE, &numerator, &denominator)) || denominator == 0 || width == 0)
            continue;
        const double rate = static_cast<double>(numerator) / denominator;
        double cost = std::abs(static_cast<double>(width) - kWidth) + std::abs(static_cast<double>(height) - kHeight);
        cost = cost * 1000.0 + (rate + 0.01 < picturesPerSecond ? 500.0 : rate) + (format == MFVideoFormat_MJPG || format == MFVideoFormat_H264 ? 100.0 : 0.0);
        if (best == nullptr || cost < bestCost)
        {
            best = type;
            bestCost = cost;
        }
    }
    if (best != nullptr)
        handler->SetCurrentMediaType(best.Get());
}

// The frames as they come, on Media Foundation's own threads; the newest is kept.
class Frames final : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>, IMFSourceReaderCallback>
{
  public:
    IFACEMETHODIMP OnReadSample(HRESULT result, DWORD, DWORD flags, LONGLONG, IMFSample* sample) override
    {
        {
            std::lock_guard lock(m_Mutex);
            m_Result = FAILED(result) ? result : (flags & (MF_SOURCE_READERF_ERROR | MF_SOURCE_READERF_ENDOFSTREAM)) != 0 ? MF_E_SHUTDOWN : S_OK;
            m_Sample = sample;
            m_Came = true;
        }
        m_Wake.notify_one();
        return S_OK;
    }
    IFACEMETHODIMP OnFlush(DWORD) override
    {
        return S_OK;
    }
    IFACEMETHODIMP OnEvent(DWORD, IMFMediaEvent*) override
    {
        return S_OK;
    }

    // Whether an answer came: a sample (null for a tick of the stream) or why there will be no more.
    bool Wait(ComPtr<IMFSample>& sample, HRESULT& result)
    {
        std::unique_lock lock(m_Mutex);
        if (!m_Wake.wait_for(lock, kWait, [this] { return m_Came; }))
            return false;
        m_Came = false;
        sample = std::move(m_Sample);
        result = m_Result;
        return true;
    }

  private:
    std::mutex m_Mutex;
    std::condition_variable m_Wake;
    ComPtr<IMFSample> m_Sample;
    HRESULT m_Result = S_OK;
    bool m_Came = false;
};
} // namespace

struct CameraCapture::Device
{
    Foundation foundation; // the last to go
    ComPtr<IMFMediaSource> source;
    ComPtr<IMFSourceReader> reader;
    ComPtr<Frames> frames;
    std::string name;
    UINT32 width = 0;
    UINT32 height = 0;
    LONG stride = 0;
    int waits = 0;

    ~Device()
    {
        reader.Reset();
        if (source != nullptr)
            source->Shutdown();
    }

    bool ReadFormat()
    {
        ComPtr<IMFMediaType> type;
        if (FAILED(reader->GetCurrentMediaType(kVideo, &type)) || FAILED(MFGetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, &width, &height)))
            return false;
        UINT32 value = 0;
        stride = SUCCEEDED(type->GetUINT32(MF_MT_DEFAULT_STRIDE, &value)) ? static_cast<LONG>(value) : static_cast<LONG>(width * 4);
        return width > 0 && height > 0;
    }

    bool Read(IMFSample* sample, Image::Image8& picture)
    {
        ComPtr<IMFMediaBuffer> buffer;
        if (FAILED(sample->ConvertToContiguousBuffer(&buffer)))
            return false;
        ComPtr<IMF2DBuffer> flat;
        BYTE* rows = nullptr;
        LONG pitch = 0;
        DWORD length = 0;
        const bool two = SUCCEEDED(buffer.As(&flat)) && SUCCEEDED(flat->Lock2D(&rows, &pitch));
        if (!two)
        {
            if (FAILED(buffer->Lock(&rows, nullptr, &length)))
                return false;
            pitch = stride;
            if (length < static_cast<std::size_t>(std::abs(pitch)) * height)
            {
                buffer->Unlock();
                return false;
            }
            // Rows from the bottom: the first is the last in memory.
            if (pitch < 0)
                rows += static_cast<std::ptrdiff_t>(-pitch) * (static_cast<std::ptrdiff_t>(height) - 1);
        }
        picture.Width = width;
        picture.Height = height;
        picture.Channels = 3;
        picture.Valid = true;
        picture.Pixels.resize(static_cast<std::size_t>(width) * height * 3u);
        for (UINT32 row = 0; row < height; ++row)
        {
            const BYTE* from = rows + static_cast<std::ptrdiff_t>(pitch) * static_cast<std::ptrdiff_t>(row);
            std::uint8_t* to = picture.Pixels.data() + static_cast<std::size_t>(row) * width * 3u;
            for (UINT32 column = 0; column < width; ++column, from += 4, to += 3)
            {
                to[0] = from[2];
                to[1] = from[1];
                to[2] = from[0];
            }
        }
        if (two)
            flat->Unlock2D();
        else
            buffer->Unlock();
        return true;
    }
};

std::vector<CameraInfo> ListCameras()
{
    const Foundation foundation;
    std::vector<CameraInfo> cameras;
    for (const ComPtr<IMFActivate>& activate : Activates())
        cameras.push_back({Text(activate.Get(), MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK), Text(activate.Get(), MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME)});
    return cameras;
}

CameraCapture::CameraCapture() : m_Device(std::make_unique<Device>())
{
}

CameraCapture::~CameraCapture() = default;

std::unique_ptr<CameraCapture> CameraCapture::Open(const std::string& id, float picturesPerSecond, std::string& error)
{
    std::unique_ptr<CameraCapture> capture(new CameraCapture());
    Device& device = *capture->m_Device;
    ComPtr<IMFActivate> chosen;
    for (const ComPtr<IMFActivate>& activate : Activates())
        if (chosen == nullptr && (id.empty() || Text(activate.Get(), MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK) == id))
            chosen = activate;
    if (chosen == nullptr)
    {
        error = id.empty() ? "there is no camera" : std::format("there is no camera {}", id);
        return nullptr;
    }
    device.name = Text(chosen.Get(), MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME);
    const auto fail = [&](HRESULT result)
    {
        error = std::format("the camera '{}' could not be set up ({})", device.name, Why(result));
        return nullptr;
    };
    HRESULT result = chosen->ActivateObject(IID_PPV_ARGS(&device.source));
    if (FAILED(result))
        return fail(result);
    ChooseFormat(device.source.Get(), picturesPerSecond);
    device.frames = Microsoft::WRL::Make<Frames>();
    ComPtr<IMFAttributes> settings;
    if (FAILED(result = MFCreateAttributes(&settings, 3)) || FAILED(result = settings->SetUnknown(MF_SOURCE_READER_ASYNC_CALLBACK, device.frames.Get())) ||
        FAILED(result = settings->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE)) ||
        FAILED(result = settings->SetUINT32(MF_SOURCE_READER_DISCONNECT_MEDIASOURCE_ON_SHUTDOWN, TRUE)) ||
        FAILED(result = MFCreateSourceReaderFromMediaSource(device.source.Get(), settings.Get(), &device.reader)))
        return fail(result);
    ComPtr<IMFMediaType> wanted;
    if (FAILED(result = MFCreateMediaType(&wanted)) || FAILED(result = wanted->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video)) ||
        FAILED(result = wanted->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32)) || FAILED(result = device.reader->SetCurrentMediaType(kVideo, nullptr, wanted.Get())))
        return fail(result);
    if (!device.ReadFormat())
        return fail(MF_E_INVALIDMEDIATYPE);
    if (FAILED(result = device.reader->ReadSample(kVideo, 0, nullptr, nullptr, nullptr, nullptr)))
        return fail(result);
    return capture;
}

CameraCapture::Result CameraCapture::Next(bool wanted, Image::Image8& picture, std::string& error)
{
    Device& device = *m_Device;
    ComPtr<IMFSample> sample;
    HRESULT result = S_OK;
    if (!device.frames->Wait(sample, result))
    {
        if (++device.waits <= kLostWaits)
            return Result::Nothing;
        error = std::format("the camera '{}' gives no pictures", device.name);
        return Result::Lost;
    }
    if (SUCCEEDED(result))
        result = device.reader->ReadSample(kVideo, 0, nullptr, nullptr, nullptr, nullptr);
    if (FAILED(result))
    {
        error = std::format("the camera '{}' stopped ({})", device.name, Why(result));
        return Result::Lost;
    }
    if (sample == nullptr)
        return Result::Nothing;
    device.waits = 0;
    // The camera may change its picture's size as it runs.
    return wanted && device.ReadFormat() && device.Read(sample.Get(), picture) ? Result::Frame : Result::Nothing;
}

const std::string& CameraCapture::Name() const
{
    return m_Device->name;
}

} // namespace GameEngine::Vision
