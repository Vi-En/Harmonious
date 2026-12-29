#pragma once

#include "harmonious/library/TrackMetadata.h"

#include <string>
#include <vector>

namespace harmonious {

class CueSheetParser {
public:
    // Parses a standalone local .cue file into virtual TrackRecord entries.
    static std::vector<TrackRecord> parseFile(const std::string& cuePath,
                                              std::vector<std::string>* referencedImagePaths = nullptr);

    // Parses embedded CUESHEET tag text belonging to audioPath.
    static std::vector<TrackRecord> parseEmbedded(const std::string& cueText,
                                                  const std::string& audioPath);

private:
    static std::vector<TrackRecord> parseTextInternal(const std::string& cueText,
                                                      const std::string& baseDir,
                                                      const std::string& cueSourcePath,
                                                      const std::string& forcedAudioPath,
                                                      std::vector<std::string>* referencedImagePaths);
};

} // namespace harmonious
