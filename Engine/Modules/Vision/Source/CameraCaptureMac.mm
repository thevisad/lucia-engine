// Cameras on macOS, through AVFoundation: the latest frame as BGRA, kept until the next.
#include "CameraCapture.h"

#import <AVFoundation/AVFoundation.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <format>
#include <mutex>

// Takes the frames on its own queue and keeps the newest.
@interface GECameraFrames : NSObject <AVCaptureVideoDataOutputSampleBufferDelegate>
- (bool)waitFor:(std::chrono::milliseconds)time;
// The newest frame, the caller's to release; null when there is none since the last.
- (CVPixelBufferRef)take;
@end

@implementation GECameraFrames
{
    std::mutex m_Mutex;
    std::condition_variable m_Came;
    CVPixelBufferRef m_Newest;
}

- (void)captureOutput:(AVCaptureOutput*)output didOutputSampleBuffer:(CMSampleBufferRef)sample fromConnection:(AVCaptureConnection*)connection
{
    CVPixelBufferRef frame = CMSampleBufferGetImageBuffer(sample);
    if (frame == nullptr)
        return;
    CVPixelBufferRetain(frame);
    {
        std::lock_guard lock(m_Mutex);
        std::swap(frame, m_Newest);
    }
    CVPixelBufferRelease(frame);
    m_Came.notify_one();
}

- (bool)waitFor:(std::chrono::milliseconds)time
{
    std::unique_lock lock(m_Mutex);
    return m_Came.wait_for(lock, time, [self] { return m_Newest != nullptr; });
}

- (CVPixelBufferRef)take
{
    std::lock_guard lock(m_Mutex);
    CVPixelBufferRef frame = m_Newest;
    m_Newest = nullptr;
    return frame;
}

- (void)dealloc
{
    CVPixelBufferRelease(m_Newest);
}
@end

namespace GameEngine::Vision
{

namespace
{
constexpr std::chrono::milliseconds kWait{200};
// A camera that gives no frame for this many waits is lost.
constexpr int kLostWaits = 25;
// How long the question whether the program may use the camera may stay open.
constexpr int64_t kAskedSeconds = 120;

std::string Utf8(NSString* text)
{
    const char* utf8 = text.UTF8String;
    return utf8 != nullptr ? utf8 : "";
}

NSArray<AVCaptureDevice*>* Devices()
{
    NSMutableArray<AVCaptureDeviceType>* types = [NSMutableArray arrayWithObject:AVCaptureDeviceTypeBuiltInWideAngleCamera];
    if (@available(macOS 14.0, *))
        [types addObject:AVCaptureDeviceTypeExternal];
    return [AVCaptureDeviceDiscoverySession discoverySessionWithDeviceTypes:types
                                                                  mediaType:AVMediaTypeVideo
                                                                   position:AVCaptureDevicePositionUnspecified]
        .devices;
}

// Whether the program may use the camera; asks the user the first time, and waits for the answer.
bool Allowed()
{
    switch ([AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeVideo])
    {
    case AVAuthorizationStatusAuthorized:
        return true;
    case AVAuthorizationStatusNotDetermined:
    {
        __block bool allowed = false;
        dispatch_semaphore_t answered = dispatch_semaphore_create(0);
        [AVCaptureDevice requestAccessForMediaType:AVMediaTypeVideo
                                 completionHandler:^(BOOL granted) {
                                   allowed = granted;
                                   dispatch_semaphore_signal(answered);
                                 }];
        return dispatch_semaphore_wait(answered, dispatch_time(DISPATCH_TIME_NOW, kAskedSeconds * NSEC_PER_SEC)) == 0 && allowed;
    }
    default:
        return false;
    }
}
} // namespace

struct CameraCapture::Device
{
    AVCaptureDevice* device = nil;
    AVCaptureSession* session = nil;
    GECameraFrames* frames = nil;
    std::string name;
    int waits = 0;

    ~Device()
    {
        if (session != nil)
            [session stopRunning];
    }
};

std::vector<CameraInfo> ListCameras()
{
    std::vector<CameraInfo> cameras;
    @autoreleasepool
    {
        for (AVCaptureDevice* device in Devices())
            cameras.push_back({Utf8(device.uniqueID), Utf8(device.localizedName)});
    }
    return cameras;
}

CameraCapture::CameraCapture() : m_Device(std::make_unique<Device>())
{
}

CameraCapture::~CameraCapture() = default;

std::unique_ptr<CameraCapture> CameraCapture::Open(const std::string& id, float picturesPerSecond, std::string& error)
{
    @autoreleasepool
    {
        std::unique_ptr<CameraCapture> capture(new CameraCapture());
        Device& device = *capture->m_Device;
        for (AVCaptureDevice* found in Devices())
            if (device.device == nil && (id.empty() || Utf8(found.uniqueID) == id))
                device.device = found;
        if (device.device == nil)
        {
            error = id.empty() ? "there is no camera" : std::format("there is no camera {}", id);
            return nullptr;
        }
        device.name = Utf8(device.device.localizedName);
        if (!Allowed())
        {
            error = std::format("the camera '{}' may not be used (System Settings, Privacy & Security, Camera)", device.name);
            return nullptr;
        }
        NSError* failed = nil;
        AVCaptureDeviceInput* input = [AVCaptureDeviceInput deviceInputWithDevice:device.device error:&failed];
        device.session = [[AVCaptureSession alloc] init];
        AVCaptureVideoDataOutput* output = [[AVCaptureVideoDataOutput alloc] init];
        output.videoSettings = @{(__bridge NSString*)kCVPixelBufferPixelFormatTypeKey : @(kCVPixelFormatType_32BGRA)};
        output.alwaysDiscardsLateVideoFrames = YES;
        if (input == nil || ![device.session canAddInput:input] || ![device.session canAddOutput:output])
        {
            error = std::format("the camera '{}' could not be set up ({})", device.name,
                                failed != nil ? Utf8(failed.localizedDescription) : "another program is using it");
            return nullptr;
        }
        [device.session beginConfiguration];
        if ([device.session canSetSessionPreset:AVCaptureSessionPreset640x480])
            device.session.sessionPreset = AVCaptureSessionPreset640x480;
        [device.session addInput:input];
        [device.session addOutput:output];
        [device.session commitConfiguration];
        device.frames = [[GECameraFrames alloc] init];
        [output setSampleBufferDelegate:device.frames
                                  queue:dispatch_queue_create("engine.camera", dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_UTILITY, 0))];
        [device.session startRunning];
        // The slowest rate there is of at least picturesPerSecond; the session's preset set another when it started.
        double best = 0.0;
        for (AVFrameRateRange* range in device.device.activeFormat.videoSupportedFrameRateRanges)
            if (range.maxFrameRate + 0.01 >= picturesPerSecond)
            {
                const double rate = std::max<double>(range.minFrameRate, picturesPerSecond);
                best = best == 0.0 ? rate : std::min(best, rate);
            }
        if (best > 0.0 && [device.device lockForConfiguration:nil])
        {
            const CMTime interval = CMTimeMakeWithSeconds(1.0 / best, 600000);
            @try
            {
                device.device.activeVideoMinFrameDuration = interval;
                device.device.activeVideoMaxFrameDuration = interval;
            }
            @catch (NSException*)
            {
                // A camera that takes only its own exact rates keeps the one it has.
            }
            [device.device unlockForConfiguration];
        }
        return capture;
    }
}

CameraCapture::Result CameraCapture::Next(bool wanted, Image::Image8& picture, std::string& error)
{
    @autoreleasepool
    {
        Device& device = *m_Device;
        if (![device.frames waitFor:kWait])
        {
            if (!device.device.connected || ++device.waits > kLostWaits)
            {
                error = std::format("the camera '{}' {}", device.name, device.device.connected ? "gives no pictures" : "was unplugged");
                return Result::Lost;
            }
            return Result::Nothing;
        }
        device.waits = 0;
        CVPixelBufferRef frame = [device.frames take];
        if (frame == nullptr)
            return Result::Nothing;
        bool good = wanted && CVPixelBufferGetPixelFormatType(frame) == kCVPixelFormatType_32BGRA &&
                    CVPixelBufferLockBaseAddress(frame, kCVPixelBufferLock_ReadOnly) == kCVReturnSuccess;
        if (good)
        {
            const std::size_t width = CVPixelBufferGetWidth(frame), height = CVPixelBufferGetHeight(frame), stride = CVPixelBufferGetBytesPerRow(frame);
            const auto* rows = static_cast<const std::uint8_t*>(CVPixelBufferGetBaseAddress(frame));
            picture.Width = static_cast<std::uint32_t>(width);
            picture.Height = static_cast<std::uint32_t>(height);
            picture.Channels = 3;
            picture.Valid = true;
            picture.Pixels.resize(width * height * 3);
            for (std::size_t row = 0; row < height; ++row)
            {
                const std::uint8_t* from = rows + row * stride;
                std::uint8_t* to = picture.Pixels.data() + row * width * 3;
                for (std::size_t column = 0; column < width; ++column, from += 4, to += 3)
                {
                    to[0] = from[2];
                    to[1] = from[1];
                    to[2] = from[0];
                }
            }
            CVPixelBufferUnlockBaseAddress(frame, kCVPixelBufferLock_ReadOnly);
        }
        CVPixelBufferRelease(frame);
        return good ? Result::Frame : Result::Nothing;
    }
}

const std::string& CameraCapture::Name() const
{
    return m_Device->name;
}

} // namespace GameEngine::Vision
