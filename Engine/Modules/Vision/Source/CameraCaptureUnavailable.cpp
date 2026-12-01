// Cameras where the engine has no capture yet: there are none.
#include "CameraCapture.h"

namespace GameEngine::Vision
{

struct CameraCapture::Device
{
    std::string name;
};

std::vector<CameraInfo> ListCameras()
{
    return {};
}

std::unique_ptr<CameraCapture> CameraCapture::Open(const std::string&, float, std::string& error)
{
    error = "cameras are not available on this platform";
    return nullptr;
}

CameraCapture::CameraCapture() = default;
CameraCapture::~CameraCapture() = default;

CameraCapture::Result CameraCapture::Next(bool, Image::Image8&, std::string&)
{
    return Result::Lost;
}

const std::string& CameraCapture::Name() const
{
    return m_Device->name;
}

} // namespace GameEngine::Vision
