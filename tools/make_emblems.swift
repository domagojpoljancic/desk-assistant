// Club emblems for the football page: downloads one per club of the leagues in dashboard/config.h
// and writes them, tiny, to dashboard/emblems.h. Mac only:  make emblems
// Clubs without a usable picture are listed at the end; the display then shows just their name.
import AppKit
let size = 20, big = 200, edge = 10          // big: working size, so that empty borders can be cut off
let args = CommandLine.arguments
guard args.count == 3, let config = try? String(contentsOfFile: args[1], encoding: .utf8) else { print("use: make_emblems <config.h> <output.h>"); exit(1) }

func get(_ address: String) -> Data? {
    guard let url = URL(string: address) ?? URL(string: address.addingPercentEncoding(withAllowedCharacters: .urlQueryAllowed) ?? "") else { return nil }
    var ask = URLRequest(url: url, timeoutInterval: 30)
    ask.setValue("desk-dashboard/1.0 (hobby display)", forHTTPHeaderField: "User-Agent")
    for wait in [0, 3, 8] as [UInt32] {      // some servers want a pause between pictures
        sleep(wait)
        let done = DispatchSemaphore(value: 0)
        var out: Data?
        URLSession.shared.dataTask(with: ask) { d, r, _ in
            if (r as? HTTPURLResponse)?.statusCode == 200 { out = d }
            done.signal()
        }.resume()
        done.wait()
        if out != nil { return out }
    }
    return nil
}
func list(_ d: Data?) -> Any? { d.flatMap { try? JSONSerialization.jsonObject(with: $0) } }

func canvas(_ n: Int) -> NSBitmapImageRep {
    NSBitmapImageRep(bitmapDataPlanes: nil, pixelsWide: n, pixelsHigh: n, bitsPerSample: 8, samplesPerPixel: 4, hasAlpha: true, isPlanar: false, colorSpaceName: .deviceRGB, bytesPerRow: n * 4, bitsPerPixel: 32)!
}
func draw(_ img: NSImage, from: NSRect, on rep: NSBitmapImageRep, in to: NSRect) {
    NSGraphicsContext.current = NSGraphicsContext(bitmapImageRep: rep)
    NSGraphicsContext.current!.imageInterpolation = .high
    img.draw(in: to, from: from, operation: .copy, fraction: 1)
    NSGraphicsContext.current!.flushGraphics()
}

func emblem(_ data: Data) -> [UInt8]? {
    guard let img = NSImage(data: data), img.size.width > 0, img.size.height > 0 else { return nil }
    let work = canvas(big), k = Double(big - 2 * edge) / max(img.size.width, img.size.height)
    let w = img.size.width * k, h = img.size.height * k
    draw(img, from: .zero, on: work, in: NSRect(x: (Double(big) - w) / 2, y: (Double(big) - h) / 2, width: w, height: h))
    let p = work.bitmapData!
    // A white background around the emblem goes: everything white that can be reached from the border
    let x0 = Int((Double(big) - w) / 2) + 2, y0 = Int((Double(big) - h) / 2) + 2
    func white(_ i: Int) -> Bool { p[i * 4 + 3] > 200 && min(p[i * 4], p[i * 4 + 1], p[i * 4 + 2]) > 235 }
    let corners = [(x0, y0), (big - 1 - x0, y0), (x0, big - 1 - y0), (big - 1 - x0, big - 1 - y0)]
    if corners.allSatisfy({ white($0.1 * big + $0.0) }) {
        var next = [0], seen = [Bool](repeating: false, count: big * big)
        seen[0] = true
        while let i = next.popLast() {
            for c in 0..<4 { p[i * 4 + c] = 0 }
            for (dx, dy) in [(1, 0), (-1, 0), (0, 1), (0, -1)] {
                let x = i % big + dx, y = i / big + dy, j = y * big + x
                guard x >= 0, y >= 0, x < big, y < big, !seen[j], white(j) || p[j * 4 + 3] < 250 else { continue }
                seen[j] = true
                next.append(j)
            }
        }
    }
    // A dark emblem would vanish on the dark screen: it gets a white outline
    let solid = (0..<(big * big)).map { p[$0 * 4 + 3] > 127 }
    var light = 0, rim = 0
    for i in 0..<(big * big) where solid[i] && (!solid[i - 1] || !solid[i + 1] || !solid[i - big] || !solid[i + big]) {
        light += (Int(p[i * 4]) * 3 + Int(p[i * 4 + 1]) * 6 + Int(p[i * 4 + 2])) / 10
        rim += 1
    }
    if rim > 0 && light / rim < 70 {
        let wide = 8
        for i in 0..<(big * big) where solid[i] {
            for dy in -wide...wide { for dx in -wide...wide where dx * dx + dy * dy <= wide * wide {
                let j = i + dy * big + dx, a = Int(p[j * 4 + 3])
                if a < 255 && !solid[j] { for c in 0..<3 { p[j * 4 + c] = UInt8(min(255, Int(p[j * 4 + c]) + 255 - a)) }; p[j * 4 + 3] = 255 }
            } }
        }
    }
    var l = big, r = -1, t = big, b = -1
    for i in 0..<(big * big) where p[i * 4 + 3] > 40 { l = min(l, i % big); r = max(r, i % big); t = min(t, i / big); b = max(b, i / big) }
    guard r > l, b > t else { return nil }
    let cut = NSImage(size: NSSize(width: big, height: big))
    cut.addRepresentation(work)
    let cw = Double(r - l + 1), ch = Double(b - t + 1), s = Double(size) / max(cw, ch)
    let small = canvas(size)
    draw(cut, from: NSRect(x: Double(l), y: Double(big - 1 - b), width: cw, height: ch), on: small,
         in: NSRect(x: (Double(size) - cw * s) / 2, y: (Double(size) - ch * s) / 2, width: cw * s, height: ch * s))
    let q = small.bitmapData!
    var out: [UInt8] = []
    for i in 0..<(size * size) {
        let a = Int(q[i * 4 + 3])            // the colors come multiplied with the transparency
        func c(_ n: Int) -> Int { a == 0 ? 0 : min(255, Int(q[i * 4 + n]) * 255 / a) }
        let v = (c(0) >> 3) << 11 | (c(1) >> 2) << 5 | c(2) >> 3
        out += [UInt8(v & 255), UInt8(v >> 8), UInt8(a)]
    }
    return out
}

// The names as the display shows them, see fetchLeague() in football.h
func shown(_ name: String) -> String {
    var n = name == "S04" ? "Schalke" : name
    for (a, b) in [("ä", "ae"), ("ö", "oe"), ("ü", "ue"), ("Ä", "Ae"), ("Ö", "Oe"), ("Ü", "Ue"), ("ß", "ss")] { n = n.replacingOccurrences(of: a, with: b) }
    return String(n.prefix(23))
}

var clubs: [(String, String)] = []           // name, address of the picture
let lines = config.split(separator: "\n").map { $0.trimmingCharacters(in: .whitespaces) }.filter { $0.hasPrefix("{") }
let now = Calendar.current.dateComponents([.year, .month], from: Date())
let season = now.year! - (now.month! < 7 ? 1 : 0)
for line in lines {
    if line.contains("PREMIER_LEAGUE") {
        let all = list(get("https://fantasy.premierleague.com/api/bootstrap-static/")) as? [String: Any]
        for t in all?["teams"] as? [[String: Any]] ?? [] {
            clubs.append((shown(t["name"] as? String ?? ""), "https://resources.premierleague.com/premierleague/badges/70/t\(t["code"] ?? 0).png"))
        }
    } else if line.contains("OPENLIGADB") {
        let id = line.components(separatedBy: "\"").dropLast().last ?? ""
        for t in list(get("https://api.openligadb.de/getavailableteams/\(id)/\(season)")) as? [[String: Any]] ?? [] {
            let short = t["shortName"] as? String ?? ""
            clubs.append((shown(short.isEmpty ? t["teamName"] as? String ?? "" : short), t["teamIconUrl"] as? String ?? ""))
        }
    }
}
guard !clubs.isEmpty else { print("No clubs found. Are there leagues in \(args[1]), and is the internet reachable?"); exit(1) }

var out = "#pragma once\n// Made by tools/make_emblems.swift. Club emblems are trademarks: git-ignored, for your own display only.\n#include <stdint.h>\nconst int EMBLEM_SIZE = \(size);\nstruct Emblem { const char *club; uint8_t pixels[\(size * size * 3)]; };\nconst Emblem EMBLEMS[] = {\n"
var missing: [String] = [], made = 0
for (name, address) in clubs {
    guard let d = get(address), let e = emblem(d) else { missing.append("\(name)  \(address)"); continue }
    out += "{ \"\(name.replacingOccurrences(of: "\"", with: ""))\", {" + e.map(String.init).joined(separator: ",") + "} },\n"
    made += 1
}
guard made > 0 else { print("None of the pictures could be loaded, nothing was changed."); exit(1) }
try! (out + "};\n").write(toFile: args[2], atomically: true, encoding: .utf8)
print("written: \(args[2]), \(made) of \(clubs.count) clubs")
if !missing.isEmpty { print("without an emblem:\n  " + missing.joined(separator: "\n  ")) }
