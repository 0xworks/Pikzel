#pragma once

namespace Pikzel {

// Hears a scene's spatial sounds: they are attenuated, panned and doppler-shifted by where they
// are relative to this entity. It usually goes on the camera's entity.
//
// A scene has one listener in use at a time: the one on the active camera's entity if there is
// one, or else the first found (see AudioSystem). Without one, spatial sounds are heard from the
// scene's origin.
struct AudioListener {
   // A linear factor applied to everything the world plays: 1 as mixed, 0 for silence. Fades the
   // whole scene out and in, at a transition say, without touching every emitter.
   float Volume = 1.0f;
};

}
