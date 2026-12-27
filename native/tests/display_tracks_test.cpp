#include "../session/display_tracks.hpp"
#include "../media/receive_offer.hpp"
#include <cassert>
#include <iostream>
using namespace ad::control;
static void reject(auto action) {
    try {
        action();
    } catch (const ad::auth::Invalid &) {
        return;
    }
    assert(false);
}
int main() {
    std::string fp = "00";
    for (int i = 0; i < 31; i++)
        fp += ":01";
    const std::string data = "v=0\r\na=fingerprint:sha-256 " + fp +
                             "\r\nm=application 9 UDP/DTLS/SCTP webrtc-datachannel\r\na=mid:0\r\n";
    const auto fingerprint = ad::auth::dataFingerprint(data);
    auto track = [](std::string mid, std::string id) {
        return "m=video 9 UDP/TLS/RTP/SAVPF 96\r\na=mid:" + mid + "\r\n" +
               (id.empty() ? std::string("a=recvonly\r\n") : "a=sendonly\r\na=msid:screen " + id + "\r\n");
    };
    auto one = track("1", "display-1"), two = track("2", "display-2"), offer = data + one + two,
         answer = data + track("1", "") + track("2", "");
    reject([] { DisplayTracks(1); });
    reject([] { DisplayTracks(9); });
    reject([&] { ad::auth::descriptionFingerprint(offer, true); });
    reject([&] { ad::auth::dataFingerprint(offer); });
    DisplayTracks layout(2);
    assert(layout.count() == 2 && layout.id(1) == "display-2" && !layout.ready());
    reject([&] { layout.id(2); });
    reject([&] { layout.answer(answer, fingerprint); });
    for (const auto &bad :
         {data + one, data + two + one, data + one + two + track("3", "display-3"),
          data + one + track("0", "display-2"), one + data + two, data + one + track("1", "display-2"),
          data + one + track("2", "display-1"), data + one + track("2", ""), offer + "a=sendrecv\r\n",
          offer + "m=audio 9 UDP 0\r\n", offer + "a=mid:3\r\n", offer + "a=msid:screen display-2\r\n",
          offer + "a=fingerprint:sha-256 02" + fp.substr(2) + "\r\n"})
        reject([&] { layout.offer(bad, fingerprint); });
    reject([&] { layout.offer(offer, "bad"); });
    reject([&] { layout.offeredSlot("1"); });
    layout.offer(offer, fingerprint);
    assert(layout.offeredSlot("2") == 1 && layout.offeredSlot("1") == 0);
    reject([&] { layout.offeredSlot("0"); });
    bool vp8 = false;
    auto first = one + "a=rtpmap:96 H264/90000\r\n";
    auto second = two;
    second.replace(second.find(" 96\r"), 3, " 98 97");
    second += "a=rtpmap:97 VP8/90000\r\na=rtpmap:98 H264/90000\r\na=rtcp-fb:98 nack\r\n";
    auto filtered = ad::media::receiveVideo(data + first + second, vp8, false, 2);
    assert(!vp8 && filtered.find("rtpmap:97") == filtered.npos &&
           filtered.find("rtpmap:98 H264") != filtered.npos &&
           filtered.find("rtpmap:96 H264") != filtered.npos &&
           filtered.find("rtcp-fb:98 nack") != filtered.npos);
    using ad::media::offersDisplayEstimate;
    const auto remb = first + "a=rtcp-fb:96 goog-remb\r\na=rtcp-fb:* transport-cc\r\n"
                              "a=extmap:4 http://example.invalid/transport-wide-cc-02\r\n";
    auto estimate = [&](const std::string &a, const std::string &b) {
        return ad::media::receiveVideo(data + a + b, vp8, true, 2);
    };
    assert(!offersDisplayEstimate(filtered, 2));
    assert(!offersDisplayEstimate(estimate(remb, second + "a=rtcp-fb:97 goog-remb\r\n"), 2));
    assert(!offersDisplayEstimate(estimate(first, second + "a=rtcp-fb:* goog-remb\r\n"), 2));
    auto both = estimate(remb, second + "a=rtcp-fb:98 goog-remb\r\n");
    assert(offersDisplayEstimate(both, 2) && !offersDisplayEstimate(both, 3));
    assert(both.find("transport-cc") == both.npos && both.find("transport-wide-cc") == both.npos);
    auto multiple = second;
    multiple.replace(multiple.find("VP8"), 3, "H264");
    assert(!offersDisplayEstimate(estimate(remb, multiple + "a=rtcp-fb:98 goog-remb\r\n"), 2));
    assert(offersDisplayEstimate(estimate(remb, multiple + "a=rtcp-fb:* goog-remb\r\n"), 2));
    assert(offersDisplayEstimate(estimate(remb, multiple + "a=rtcp-fb:97 goog-remb\r\n"
                                                           "a=rtcp-fb:98 goog-remb\r\n"),
                                 2));
    reject([&] { ad::media::receiveVideo(data + first + second, vp8); });
    reject([&] { ad::media::receiveVideo(data + first + two + "a=rtpmap:96 VP8/90000\r\n", vp8, false, 2); });
    reject([&] { layout.offer(offer, fingerprint); });
    reject([&] { layout.answer(answer, "bad"); });
    reject([&] { layout.answer(data + track("2", "") + track("1", ""), fingerprint); });
    reject([&] { layout.answer(data + track("1", "") + two, fingerprint); });
    assert(!layout.ready());
    reject([&] { layout.mid(0); });
    layout.answer(answer, fingerprint);
    assert(layout.ready() && layout.mid(0) == "1" && layout.mid(1) == "2");
    reject([&] { layout.mid(2); });
    reject([&] { layout.answer(answer, fingerprint); });
    std::cout << "PASS multi-track scope, count, direction, identity, replay, DTLS binding; single-video "
                 "gate preserved\n";
}
