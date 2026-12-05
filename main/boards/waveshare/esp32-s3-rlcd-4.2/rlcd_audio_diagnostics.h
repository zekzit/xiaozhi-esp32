#pragma once

class AudioService;
class Button;

namespace rlcd_audio_diagnostics {

void Start(Button& key, AudioService& audio);

}  // namespace rlcd_audio_diagnostics
