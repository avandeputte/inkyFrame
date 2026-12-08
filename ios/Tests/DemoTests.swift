import XCTest
@testable import inkyFrame

/// The frame inside the app answers the way a real one does.
@MainActor
final class DemoTests: XCTestCase {
    func testDemoFrame() throws {
        let folder = FileManager.default.temporaryDirectory.appendingPathComponent("demo-" + UUID().uuidString)
        defer { try? FileManager.default.removeItem(at: folder) }
        let frame = DemoFrame(folder: folder)

        // it starts with the sample pictures that come with the app
        let listed = try frame.answer("list", [:]).json
        let photos = listed["photos"] as? [[String: Any]] ?? []
        XCTAssertEqual(photos.count, 6)
        XCTAssertEqual(listed["more"] as? Bool, false)
        let first = try XCTUnwrap(photos.first?["id"] as? String)
        let second = try XCTUnwrap(photos.dropFirst().first?["id"] as? String)
        XCTAssertEqual(try frame.answer("status", [:]).json["showing"] as? String, first)

        // a photo comes back whole, piece by piece, and is one the panel would take
        var file = Data()
        var size = 1
        while file.count < size {
            let answer = try frame.answer("get", ["id": first, "at": file.count])
            size = answer.json["size"] as? Int ?? 0
            XCTAssertFalse(answer.blob.isEmpty)
            XCTAssertLessThanOrEqual(answer.blob.count, DemoFrame.piece)
            file.append(answer.blob)
        }
        XCTAssertEqual(PhotoFile.id(of: file), first)
        XCTAssertEqual(PhotoFile.panel(of: file)?.count, Panel.frameBytes)
        XCTAssertFalse(try frame.answer("thumb", ["id": first]).blob.isEmpty)
        XCTAssertThrowsError(try frame.answer("get", ["id": first, "at": size]))
        XCTAssertThrowsError(try frame.answer("thumb", ["id": "0000000000000000"]))

        // stepping and settings
        XCTAssertEqual(try frame.answer("next", [:]).json["showing"] as? String, second)
        XCTAssertEqual(try frame.answer("prev", [:]).json["showing"] as? String, first)
        let set = try frame.answer("set", ["name": "Hall", "hang": "portrait", "paused": true, "unknown": 1]).json
        XCTAssertEqual(set["hang"] as? String, "portrait")
        XCTAssertNil(set["unknown"])

        // a photo that is sent twice is kept once; deleting the one that shows moves on to another
        XCTAssertEqual(try frame.put(file), first)
        XCTAssertEqual(try frame.answer("delete", ["ids": [first]]).json["deleted"] as? Int, 1)
        XCTAssertEqual(try frame.answer("status", [:]).json["showing"] as? String, second)
        XCTAssertEqual(try frame.put(file), first)
        XCTAssertThrowsError(try frame.put(Data("not a photo".utf8)))

        // it keeps everything: a new object over the same folder finds it again
        let again = DemoFrame(folder: folder)
        let status = try again.answer("status", [:]).json
        XCTAssertEqual(status["photos"] as? Int, 6)
        XCTAssertEqual(status["paused"] as? Bool, true)
        XCTAssertEqual(try again.answer("settings", [:]).json["name"] as? String, "Hall")
    }
}
