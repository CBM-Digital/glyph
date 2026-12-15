#include "media/PngExport.h"
#import <TargetConditionals.h>
#if TARGET_OS_OSX
#import <AppKit/AppKit.h>
#else
#import <UIKit/UIKit.h>
#endif
#include <SDL.h>
#include <SDL_syswm.h>

using namespace glyph::media;
using Completion = std::shared_ptr<Transfer>;

static NSURL* temporaryPNG(NSData* data) {
  NSURL* dir = [[[NSFileManager defaultManager] temporaryDirectory]
      URLByAppendingPathComponent:[NSUUID UUID].UUIDString isDirectory:YES];
  if (![[NSFileManager defaultManager] createDirectoryAtURL:dir withIntermediateDirectories:NO
                                               attributes:nil error:nullptr]) return nil;
  NSURL* file = [dir URLByAppendingPathComponent:@"Image.png"];
  if ([data writeToURL:file options:NSDataWritingAtomic error:nullptr]) return file;
  [[NSFileManager defaultManager] removeItemAtURL:dir error:nullptr];
  return nil;
}

#if TARGET_OS_OSX
@interface GlyphPicker : NSObject <NSSharingServicePickerDelegate, NSSharingServiceDelegate> {
@public
  Completion completion;
  Result sheetResult;
  bool detached;
}
@property BOOL saving;
@property(strong) NSSharingServicePicker* picker;
@property(strong) NSSharingService* local;
@property(strong) NSSharingService* chosen;
@property(strong) NSWindow* window;
@property(strong) NSURL* file;
@property(strong) NSData* data;
- (void)save;
- (void)finish:(Result)result;
@end

// AppKit delegates are weak. Own the complete transaction until the actual
// service finishes, including the interval after the picker disappears.
static GlyphPicker* activePicker;

static Result writeVerifiedPNG(NSData* data, NSURL* file) {
  if (!file.isFileURL || ![data writeToURL:file options:NSDataWritingAtomic error:nullptr])
    return Result::Failed;
  return [data isEqualToData:[NSData dataWithContentsOfURL:file]] ? Result::Exported : Result::Failed;
}

@implementation GlyphPicker
- (void)finish:(Result)result {
  if (activePicker != self) return;
  if (self.file) [[NSFileManager defaultManager] removeItemAtURL:self.file.URLByDeletingLastPathComponent error:nullptr];
  completion->result = result;
  activePicker = nil;
}
- (void)sheetEnded:(NSNotification*)notification {
  [NSNotificationCenter.defaultCenter removeObserver:self name:NSWindowDidEndSheetNotification object:self.window];
  detached = true;
  [self finishSaveIfReady];
}
- (void)finishSaveIfReady {
  if (!detached || sheetResult == Result::Busy) return;
  // The sheet callback can precede the dismissal animation. AppKit can leave
  // an active SDL window without keyboard focus once the sheet detaches.
  dispatch_async(dispatch_get_main_queue(), ^{
    if (activePicker != self) return;
    NSWindow* host = self.window;
    if (NSApp.active && !NSApp.hidden && !NSApp.keyWindow && host.visible &&
        !host.miniaturized && host.onActiveSpace && !host.attachedSheet)
      [host makeKeyWindow];
    [self finish:self->sheetResult];
  });
}
- (void)save {
  NSSavePanel* panel = [NSSavePanel savePanel];
  panel.nameFieldStringValue = @"Image.png";
  panel.allowedFileTypes = @[@"png"];
  sheetResult = Result::Busy;
  [NSNotificationCenter.defaultCenter addObserver:self selector:@selector(sheetEnded:)
      name:NSWindowDidEndSheetNotification object:self.window];
  [panel beginSheetModalForWindow:self.window completionHandler:^(NSModalResponse response) {
    self->sheetResult = response == NSModalResponseOK ? writeVerifiedPNG(self.data, panel.URL) : Result::Cancelled;
    [self finishSaveIfReady];
  }];
}
- (NSArray*)sharingServicePicker:(NSSharingServicePicker*)picker sharingServicesForItems:(NSArray*)items
         proposedSharingServices:(NSArray*)proposed {
  __weak GlyphPicker* weak = self;
  self.local = [[NSSharingService alloc] initWithTitle:@"Save PNG…"
      image:[NSImage imageNamed:NSImageNameFolder] alternateImage:nil handler:^{
        // AppKit may copy the service and report success as soon as this
        // handler returns. Claim the transfer before scheduling the panel.
        weak.saving = YES;
        dispatch_async(dispatch_get_main_queue(), ^{ [weak save]; });
      }];
  return [@[self.local] arrayByAddingObjectsFromArray:proposed];
}
- (id<NSSharingServiceDelegate>)sharingServicePicker:(NSSharingServicePicker*)picker
                          delegateForSharingService:(NSSharingService*)service {
  return service == self.local ? nil : self;
}
- (void)sharingServicePicker:(NSSharingServicePicker*)picker didChooseSharingService:(NSSharingService*)service {
  self.chosen = service;
  if (!service) [self finish:Result::Cancelled];
}
- (void)sharingService:(NSSharingService*)service didShareItems:(NSArray*)items {
  if (!self.saving && service != self.local) [self finish:Result::HandedOff];
}
- (void)sharingService:(NSSharingService*)service didFailToShareItems:(NSArray*)items error:(NSError*)error {
  if (!self.saving && service != self.local) [self finish:error.code == NSUserCancelledError ? Result::Cancelled : Result::Failed];
}
- (void)sharingService:(NSSharingService*)service didCompleteForItems:(NSArray*)items error:(NSError*)error {
  if (error) [self sharingService:service didFailToShareItems:items error:error];
  else [self sharingService:service didShareItems:items];
}
@end
#endif

namespace glyph::platform {
void appleExport(SDL_Window* window, Control anchor, const profile::Bytes& bytes, Completion done) {
  @autoreleasepool {
    SDL_SysWMinfo info{};
    SDL_VERSION(&info.version);
    if (!window || !SDL_GetWindowWMInfo(window, &info)) { done->result = Result::Unsupported; return; }
    NSData* data = [NSData dataWithBytes:bytes.data() length:bytes.size()];
#if TARGET_OS_OSX
    NSWindow* host = info.info.cocoa.window;
    NSView* view = host.contentView;
    if (!view || activePicker || host.attachedSheet) { done->result = Result::Failed; return; }
    GlyphPicker* owner = [GlyphPicker new];
    owner->completion = done;
    owner.window = host;
    owner.data = data;
    activePicker = owner;
    if (anchor.route == File) { [owner save]; return; }
    owner.file = temporaryPNG(data);
    if (!owner.file) { [owner finish:Result::Failed]; return; }
    owner.picker = [[NSSharingServicePicker alloc] initWithItems:@[owner.file]];
    owner.picker.delegate = owner;
    NSSize size = view.bounds.size;
    CGFloat y = view.flipped ? anchor.y : 1 - anchor.y - anchor.h;
    NSRect rect = NSMakeRect(anchor.x * size.width, y * size.height, anchor.w * size.width, anchor.h * size.height);
    [owner.picker showRelativeToRect:rect ofView:view preferredEdge:NSRectEdgeMinY];
#else
    UIViewController* host = info.info.uikit.window.rootViewController;
    if (!host.view.window || host.presentedViewController) { done->result = Result::Failed; return; }
    NSURL* file = temporaryPNG(data);
    if (!file) { done->result = Result::Failed; return; }
    UIActivityViewController* sheet = [[UIActivityViewController alloc] initWithActivityItems:@[file]
                                                                       applicationActivities:nil];
    CGSize size = host.view.bounds.size;
    sheet.popoverPresentationController.sourceView = host.view;
    sheet.popoverPresentationController.sourceRect = CGRectMake(anchor.x * size.width, anchor.y * size.height,
                                                                anchor.w * size.width, anchor.h * size.height);
    sheet.completionWithItemsHandler = ^(UIActivityType type, BOOL completed, NSArray* items, NSError* error) {
      [[NSFileManager defaultManager] removeItemAtURL:file.URLByDeletingLastPathComponent error:nullptr];
      done->result = error ? Result::Failed : completed ? Result::HandedOff : Result::Cancelled;
    };
    [host presentViewController:sheet animated:YES completion:nil];
#endif
  }
}
}
