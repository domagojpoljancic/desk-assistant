// Prints 1 while Microsoft Teams is in a call and 0 when it isn't.
// Teams keeps the Mac awake with "Microsoft Teams Call in progress" from the moment
// you join until you leave. The preview screen before joining doesn't count, although
// it already uses the microphone. Only that list is read; nothing is recorded.
import Foundation
import IOKit.pwr_mgt

func teamsInCall() -> Bool {
    var ref: Unmanaged<CFDictionary>?
    guard IOPMCopyAssertionsByProcess(&ref) == kIOReturnSuccess,
          let byProcess = ref?.takeRetainedValue() as? [NSNumber: [[String: Any]]] else { return false }
    return byProcess.values.joined().contains { ($0["AssertName"] as? String) == "Microsoft Teams Call in progress" }
}

setvbuf(stdout, nil, _IOLBF, 0)
var last: Bool?
while getppid() != 1 {   // stop when the agent is gone
    let now = teamsInCall()
    if now != last { print(now ? 1 : 0); last = now }
    Thread.sleep(forTimeInterval: 0.5)
}
