// Local opt-in AppKit smoke test. Never invoke a recipient service.
#define SDL_MAIN_HANDLED
#include "platform/AppleExport.mm"
#include <iostream>

static void pump(int ms) {
  Uint64 end = SDL_GetTicks64() + ms;
  while (SDL_GetTicks64() < end) {
    SDL_Event e;
    while (SDL_PollEvent(&e)) {}
    SDL_Delay(5);
  }
}

int main() {
  @autoreleasepool {
    SDL_SetMainReady();
    if (SDL_Init(SDL_INIT_VIDEO)) return 1;
    auto* window = SDL_CreateWindow("Glyph picker test", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                    640, 360, SDL_WINDOW_SHOWN);
    if (!window) return 2;
    pump(350);
    PngExport png;
    auto token = png.prepare({320,180,glyph::profile::Bytes(320*180*4, 187)}, 3);
    while (png.status(token) == Result::Preparing) png.step();
    NSData* reference = [NSData dataWithBytes:png.bytes.data() length:png.bytes.size()];
    auto cancelled = std::make_shared<Transfer>();
    if (@available(macOS 13.0, *)) {
      __block NSURL* path;
      __block bool offered = false;
      dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 1500 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{
        path = activePicker.file;
        offered = [activePicker.local.title isEqualToString:@"Save PNG…"] &&
            [[NSData dataWithContentsOfURL:path] isEqualToData:reference];
        [activePicker.picker close];
      });
      glyph::platform::appleExport(window, {Share,0.2,0.7,0.2,0.15}, png.bytes, cancelled);
      pump(2400);
      if (!offered || cancelled->result != Result::Cancelled || [[NSFileManager defaultManager] fileExistsAtPath:path.path]) {
        std::cerr << "Picker offered=" << offered << " status=" << int(cancelled->result.load()) << "\n";
        return 3;
      }
    }
    auto saved = std::make_shared<Transfer>();
    glyph::platform::appleExport(window, {File,0.6,0.7,0.2,0.15}, png.bytes, saved);
    NSWindow* host = activePicker.window;
    png.release(token);
    pump(800);
    NSSavePanel* panel = (NSSavePanel*)activePicker.window.attachedSheet;
    if (![panel isKindOfClass:NSSavePanel.class]) return 4;
    NSURL* dir = [[[NSFileManager defaultManager] temporaryDirectory]
        URLByAppendingPathComponent:[NSUUID UUID].UUIDString isDirectory:YES];
    if (![[NSFileManager defaultManager] createDirectoryAtURL:dir withIntermediateDirectories:NO
                                                 attributes:nil error:nullptr]) return 5;
    // Exercise the real save sheet's cancellation, then test the exact
    // post-approval writer against a private temporary destination.
    NSData* retained = activePicker.data;
    [panel cancel:nil];
    pump(800);
    if (saved->result != Result::Cancelled || ![retained isEqualToData:reference]) return 6;
    if (NSApp.active && (!host.keyWindow || SDL_GetKeyboardFocus() != window)) return 8;

    // AppKit reports the custom service as complete before its panel closes,
    // sometimes with a different service object. Only run our local handler.
    auto local = std::make_shared<Transfer>();
    activePicker = [GlyphPicker new];
    activePicker->completion = local;
    activePicker.window = host;
    activePicker.data = retained;
    activePicker.picker = [[NSSharingServicePicker alloc] initWithItems:@[retained]];
    [activePicker sharingServicePicker:activePicker.picker sharingServicesForItems:@[retained] proposedSharingServices:@[]];
    [activePicker.local performWithItems:@[retained]];
    pump(800);
    NSSharingService* other = [[NSSharingService alloc] initWithTitle:@"Save PNG…"
        image:[NSImage imageNamed:NSImageNameFolder] alternateImage:nil handler:^{}];
    [activePicker sharingService:other didCompleteForItems:@[] error:nil];
    if (local->result != Result::Busy || !activePicker.saving) return 9;
    panel = (NSSavePanel*)host.attachedSheet;
    if (![panel isKindOfClass:NSSavePanel.class]) return 10;
    [panel cancel:nil];
    pump(900);
    if (local->result != Result::Cancelled || activePicker || host.attachedSheet) return 11;
    if (NSApp.active && (!host.keyWindow || SDL_GetKeyboardFocus() != window)) return 12;
    auto status = writeVerifiedPNG(retained, [dir URLByAppendingPathComponent:@"Local.png"]);
    NSData* bytes = [NSData dataWithContentsOfURL:[dir URLByAppendingPathComponent:@"Local.png"]];
    [[NSFileManager defaultManager] removeItemAtURL:dir error:nullptr];
    SDL_DestroyWindow(window);
    SDL_Quit();
    if (status != Result::Exported || ![bytes isEqualToData:reference]) return 7;
    std::cout << "Picker cancelled, temporary PNG removed, verified local file after token release\n";
  }
}
