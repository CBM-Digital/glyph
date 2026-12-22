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
  for (int rate = 25; rate <= 400; ++rate)
    for (auto name : {":low", ":high"}) play(name, rate);
  auto peak = sound.pitchBytes();
  if (peak.pinned + peak.idle != 13361616 || peak.finishing)
    throw std::runtime_error("pitch sweep inventory");
  Mix_HaltChannel(-1);
  sound.process(shell.host());
  std::uint64_t total = 0;
  for (auto& row : sdl.inventory())
    if (row.kind == "pitch") total += *row.pcmBytes;
  if (total != sound.pitchBytes().idle || sound.pitchBytes().pinned)
    throw std::runtime_error("pitch ownership");
  std::cout << "pitch bytes " << total << '\n';
#endif
  sound.close();
  SDL_Quit();
}
