// Exercise Cocoa -> SDL -> cursor watch without pumping the render timer.
#import <Cocoa/Cocoa.h>
#include <SDL3/SDL.h>
#include <initializer_list>

bool sendNativeMouseMove(SDL_Window* window, float x, float y) {
  NSWindow* native = (__bridge NSWindow*)SDL_GetPointerProperty(
      SDL_GetWindowProperties(window), SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, nullptr);
  if (!native) return false;
  int width, height;
  SDL_GetWindowSize(window, &width, &height);
  NSEvent* event = [NSEvent mouseEventWithType:NSEventTypeMouseMoved
                                      location:NSMakePoint(x, height - y)
                                 modifierFlags:0
                                     timestamp:NSProcessInfo.processInfo.systemUptime
                                  windowNumber:native.windowNumber
                                       context:nil
                                   eventNumber:0
                                    clickCount:0
                                      pressure:0];
  [NSApp sendEvent:event];
  return true;
}

// The acute key immediately left of Backspace on a German Mac keyboard.
bool postGermanDeadGrave(SDL_Window* window) {
  NSWindow* native = (__bridge NSWindow*)SDL_GetPointerProperty(
      SDL_GetWindowProperties(window), SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, nullptr);
  NSEvent* event = [NSEvent keyEventWithType:NSEventTypeKeyDown
                                    location:NSZeroPoint
                               modifierFlags:NSEventModifierFlagShift
                                   timestamp:NSProcessInfo.processInfo.systemUptime
                                windowNumber:native.windowNumber
                                     context:nil
                                  characters:@""
                 charactersIgnoringModifiers:@""
                                   isARepeat:NO
                                     keyCode:24];
  if (![[event charactersByApplyingModifiers:NSEventModifierFlagShift] isEqualToString:@"`"])
    return false;
  [NSApp postEvent:event atStart:NO];
  return true;
}

void postNativeKey(SDL_Window* window, SDL_Keycode code, bool shortcut, bool option, bool direct) {
  NSWindow* native = (__bridge NSWindow*)SDL_GetPointerProperty(
      SDL_GetWindowProperties(window), SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, nullptr);
  NSString* chars = code == SDLK_RETURN ? @"\r" : [NSString stringWithFormat:@"%c", (int)code];
  NSEvent* event =
      [NSEvent keyEventWithType:NSEventTypeKeyDown
                             location:NSZeroPoint
                        modifierFlags:((code == SDLK_W && option)
                                           ? NSEventModifierFlagOption | NSEventModifierFlagShift
                                       : (code == SDLK_F9 || code == SDLK_F8)
                                           ? NSEventModifierFlagControl
                                       : shortcut ? (NSEventModifierFlagCommand |
                                                     (option ? NSEventModifierFlagOption
                                                             : NSEventModifierFlagShift))
                                                  : 0)
                            timestamp:NSProcessInfo.processInfo.systemUptime
                         windowNumber:native.windowNumber
                              context:nil
                           characters:chars
          charactersIgnoringModifiers:chars
                            isARepeat:NO
                              keyCode:code == SDLK_W           ? 13
                                      : code == SDLK_END       ? 119
                                      : code == SDLK_F12       ? 111
                                      : code == SDLK_F11       ? 103
                                      : code == SDLK_F8        ? 100
                                      : code == SDLK_F7        ? 98
                                      : code == SDLK_F9        ? 101
                                      : code == SDLK_RETURN    ? 36
                                      : code == SDLK_BACKSPACE ? 51
                                                               : (code == SDLK_ESCAPE ? 53 : 0)];
  if (direct)
    [NSApp sendEvent:event];
  else
    [NSApp postEvent:event atStart:NO];
}

void postNativeShift(SDL_Window* window, bool right) {
  NSWindow* native = (__bridge NSWindow*)SDL_GetPointerProperty(
      SDL_GetWindowProperties(window), SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, nullptr);
  for (bool down : {true, false}) {
    NSEvent* event = [NSEvent keyEventWithType:NSEventTypeFlagsChanged
                                      location:NSZeroPoint
                                 modifierFlags:down ? NSEventModifierFlagShift : 0
                                     timestamp:NSProcessInfo.processInfo.systemUptime
                                  windowNumber:native.windowNumber
                                       context:nil
                                    characters:@""
                   charactersIgnoringModifiers:@""
                                     isARepeat:NO
                                       keyCode:right ? 60 : 56];
    [NSApp postEvent:event atStart:NO];
  }
}
