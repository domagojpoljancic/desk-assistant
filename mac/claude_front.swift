// Prints 1 if you are looking at Claude's window right now, otherwise 0: it is the
// front-most window, the Mac isn't locked and mouse or keyboard moved in the last minute.
// Only the owner of each window is read, not its title or content.
import CoreGraphics
import Foundation

let session = CGSessionCopyCurrentDictionary() as? [String: Any] ?? [:]
let locked = (session["CGSSessionScreenIsLocked"] as? Bool) ?? false
let idle = CGEventSource.secondsSinceLastEventType(.combinedSessionState, eventType: CGEventType(rawValue: ~0)!)
let windows = CGWindowListCopyWindowInfo([.optionOnScreenOnly, .excludeDesktopElements], kCGNullWindowID) as? [[String: Any]] ?? []
let front = windows.first { ($0[kCGWindowLayer as String] as? Int) == 0 }?[kCGWindowOwnerName as String] as? String
print(!locked && idle < 60 && front == "Claude" ? 1 : 0)
