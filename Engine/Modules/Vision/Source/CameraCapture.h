#pragma once

#include "Image/PixelImage.h"

#include <memory>
#include <string>
#include <vector>

namespace GameEngine::Vision
{

/// A camera of this computer.
struct CameraInfo
{
    std::string id;
    std::string name;
};

std::vector<CameraInfo> ListCameras();

/// An open camera. Used by one thread at a time.
class CameraCapture
{
  public:
    /// Opens the camera with the id (empty: the first); null with the reason in `error` when it cannot be used. The
    /// camera is asked for about 640 by 480 pictures, at the slowest rate it has that is at least picturesPerSecond.
    static std::unique_ptr<CameraCapture> Open(const std::string& id, float picturesPerSecond, std::string& error);
    ~CameraCapture();
    CameraCapture(const CameraCapture&) = delete;
    CameraCapture& operator=(const CameraCapture&) = delete;

    enum class Result
    {
        Frame,
        Nothing,
        Lost,
    };
    /// Waits a moment for the next frame. It is dropped unless `wanted`; `picture` then holds its red, green and blue.
    Result Next(bool wanted, Image::Image8& picture, std::string& error);

    const std::string& Name() const;

  private:
    CameraCapture();
    struct Device;
    std::unique_ptr<Device> m_Device;
};

} // namespace GameEngine::Vision
