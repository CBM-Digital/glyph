static void testResidency() {
  SDL_SetMainReady();
  SDL_setenv("SDL_AUDIODRIVER", "dummy", 1);
  if (SDL_Init(SDL_INIT_AUDIO)) throw std::runtime_error(SDL_GetError());
  platform::SDLState sdl;
  runtime::RuntimeShell shell(GLYPH_SOURCE_DIR "/tests/platform/residency.glyph");
  auto& sound = sdl.output;
  sound.open(true);
  platform::loadSceneAssets(sdl, shell);
  auto play = [&](const char* name, int rate) {
    audio::AudioCommand command;
    command.asset = shell.host().vm().interner().intern(name);
    command.pitch = rate / 100.f;
    shell.host().audio().enqueue(command);
    sound.process(shell.host(), rate);
  };
#if GLYPH_HAS_SDL_MIXER
  if (!sound.mixerOpen) throw std::runtime_error(Mix_GetError());
  sound.pitchBudget = 12000;
  for (int rate = 25; rate <= 400; ++rate)
    for (auto name : {":low", ":high"}) play(name, rate);
  auto peak = sound.pitchBytes();
  if (peak.idle > sound.pitchBudget || peak.pinned + peak.idle != sound.resident || peak.finishing)
    throw std::runtime_error("pitch sweep inventory");
  Mix_HaltChannel(-1);
  sound.process(shell.host());
  std::uint64_t total = 0;
  for (auto& row : sdl.inventory())
    if (row.kind == "pitch") total += *row.pcmBytes;
  if (total > sound.pitchBudget || total != sound.pitchBytes().idle || sound.pitchBytes().pinned)
    throw std::runtime_error("pitch ownership");
  std::cout << "pitch bytes " << total << '\n';
  sound.pitchBudget = 0;
  for (int i = 0; i < 3; ++i) {
    play(":low", 25);
    sound.setPaused(true);
    sound.setFocusMuted(true);
    sound.trimPitch(0);
    if (sound.pitchBytes().pinned != 96000 || !Mix_Paused(1))
      throw std::runtime_error("paused sample evicted");
    platform::loadSceneAssets(sdl, shell, true);
    if (sound.pitchBytes().finishing != 96000 || sound.resident || !Mix_Playing(1))
      throw std::runtime_error("lost sample across activation");
    sound.setFocusMuted(false);
    sound.setPaused(false);
    for (int wait = 0; wait < 200 && Mix_Playing(1); ++wait) SDL_Delay(10);
    sound.process(shell.host());
    if (sound.pitchBytes().finishing) throw std::runtime_error("sample never retired");
  }
#else
  sound.setPaused(true);
  play(":low", 25);
  if (!sound.audioDevice || SDL_GetQueuedAudioSize(sound.audioDevice) != 192000)
    throw std::runtime_error("queued PCM");
  sound.setFocusMuted(true);
  if (SDL_GetQueuedAudioSize(sound.audioDevice)) throw std::runtime_error("mute queue");
#endif
  sound.close();
  SDL_Quit();
}
