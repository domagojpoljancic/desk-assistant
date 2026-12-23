// Turns a picture (PNG, best with a transparent background) into dashboard/team_logo.h for
// the football page's team view. Mac only:  make logo IMG=~/Downloads/club.png
import AppKit
let size = 92
let args = CommandLine.arguments
guard args.count == 3, let img = NSImage(contentsOfFile: args[1]), img.size.width > 0 else { print("use: make_logo <picture> <output.h>"); exit(1) }
let rep = NSBitmapImageRep(bitmapDataPlanes: nil, pixelsWide: size, pixelsHigh: size, bitsPerSample: 8, samplesPerPixel: 4, hasAlpha: true, isPlanar: false, colorSpaceName: .deviceRGB, bytesPerRow: size * 4, bitsPerPixel: 32)!
NSGraphicsContext.current = NSGraphicsContext(bitmapImageRep: rep)
NSGraphicsContext.current!.imageInterpolation = .high
let k = Double(size) / max(img.size.width, img.size.height), w = img.size.width * k, h = img.size.height * k
img.draw(in: NSRect(x: (Double(size) - w) / 2, y: (Double(size) - h) / 2, width: w, height: h))
var out = "#pragma once\n// Made by tools/make_logo.swift. Club logos are trademarks: git-ignored, for your own display only.\n#include <lvgl.h>\nconst int TEAM_LOGO_SIZE = \(size);\nconst uint8_t TEAM_LOGO[] = {\n"
let p = rep.bitmapData!
for i in 0..<(size * size) {
    let a = Int(p[i * 4 + 3])   // the colors come multiplied with the transparency
    func c(_ n: Int) -> Int { a == 0 ? 0 : min(255, Int(p[i * 4 + n]) * 255 / a) }
    let v = (c(0) >> 3) << 11 | (c(1) >> 2) << 5 | c(2) >> 3
    out += "\(v & 255),\(v >> 8),\(a)," + (i % 24 == 23 ? "\n" : "")
}
try! (out + "};\n").write(toFile: args[2], atomically: true, encoding: .utf8)
print("written: \(args[2])")
