#pragma once

#include "MediaPipe.h"
#include "Vision/Watcher.h"

#include <cstdint>
#include <memory>
#include <string>

namespace GameEngine::Vision
{

/// One thing looked for in pictures, with its model. Used by one thread at a time.
class SightTask
{
  public:
    /// Loads the model; null with the reason in `error` when it cannot be used.
    static std::unique_ptr<SightTask> Create(const MediaPipe& library, Script::Sight sight, const std::string& modelPath,
                                             std::string& error);
    virtual ~SightTask() = default;

    /// Looks at a picture of the size in pixels and writes its part of `seen`. `milliseconds` is later at every call.
    virtual bool Look(MpImagePtr image, Mathematics::Vector2 size, std::int64_t milliseconds, Seen& seen, std::string& error) = 0;
};

} // namespace GameEngine::Vision
