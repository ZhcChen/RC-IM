import XCTest
@testable import RedCodeNetworking

private actor PollHTTPTransport: HTTPTransport {
    var requests: [URLRequest] = []
    func data(for request: URLRequest) async throws -> (Data, HTTPURLResponse) {
        requests.append(request)
        let data = Data(#"{"poll":{"id":"p","room_id":"r","creator_id":"u","question":"Q","multiple":false,"closed_at":null},"options":[{"id":"a","label":"A","position":0,"vote_count":0},{"id":"b","label":"B","position":1,"vote_count":0}],"my_option_ids":[]}"#.utf8)
        return (data, HTTPURLResponse(url: request.url!, statusCode: 200, httpVersion: nil, headerFields: ["Content-Type":"application/json"])!)
    }
}
final class PollAPIClientTests: XCTestCase {
    func testPollLifecyclePathsBodyAndAuthorization() async throws {
        let transport = PollHTTPTransport()
        let client = PollAPIClient(apiClient: APIClient(environment: .simulatorDevelopment(), transport: transport))
        let request = try CreatePollRequest(roomID: "r", question: "Q", multiple: true, options: ["A", "B"])
        let created = try await client.create(request, token: "token")
        XCTAssertEqual(created.poll.id, "p")
        _ = try await client.get(id: "p", token: "token")
        try await client.vote(id: "p", optionIDs: ["a"], token: "token")
        try await client.clear(id: "p", token: "token")
        try await client.close(id: "p", token: "token")
        let requests = await transport.requests
        XCTAssertEqual(requests.map { $0.httpMethod! + " " + $0.url!.path }, [
            "POST /polls", "GET /polls/p", "POST /polls/p/vote", "DELETE /polls/p/vote", "DELETE /polls/p"
        ])
        XCTAssertTrue(requests.allSatisfy { $0.value(forHTTPHeaderField: "Authorization") == "Bearer token" })
        let body = try JSONSerialization.jsonObject(with: requests[0].httpBody!) as! [String: Any]
        XCTAssertEqual(body["multiple"] as? Bool, true)
        XCTAssertEqual(body["options"] as? [String], ["A", "B"])
        let vote = try JSONSerialization.jsonObject(with: requests[2].httpBody!) as! [String: Any]
        XCTAssertEqual(vote["option_ids"] as? [String], ["a"])
    }
}
