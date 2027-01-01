// Editor presence: where each player is looking, shared live but never part of the level.
#include "harness.hpp"

#include <nexlevel/core/session/client.hpp>
#include <nexlevel/core/session/host.hpp>

#include <chrono>
#include <cmath>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <thread>

using namespace nexlevel;
using namespace nexlevel::session;

namespace {

bool waitFor(const std::function<void()>& pump, const std::function<bool()>& done, int ms) {
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (std::chrono::steady_clock::now() < deadline) {
        pump();
        if (done()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return false;
}

const Presence* find(const std::vector<Presence>& v, sync::PeerId id, std::vector<Presence>& storage) {
    storage = v;
    for (auto& p : storage) if (p.peer == id) return &p;
    return nullptr;
}

void testPresence() {
    SessionHost host(GameTarget::GD2208, "Host");
    auto port = host.start(0, true);
    CHECK(port.has_value());
    if (!port) return;
    SessionClient a(GameTarget::GD2208, "A");
    a.connect("127.0.0.1", *port, host.roomKey());
    auto pumpAll = [&] { host.pump(); a.pump(); };
    CHECK(waitFor(pumpAll, [&] { return a.state() == ClientState::Joined; }, 3000));

    std::vector<Presence> tmp;
    host.setLocalPresence(100.f, 200.f, 1.5f);
    a.setLocalPresence(-30.f, 45.f, 0.5f);
    CHECK(waitFor(pumpAll, [&] {
        return find(a.presences(), SessionHost::kHostPeer, tmp) && find(host.presences(), *a.peerId(), tmp);
    }, 3000));
    auto hp = find(a.presences(), SessionHost::kHostPeer, tmp);
    CHECK(hp && hp->x == 100.f && hp->y == 200.f && hp->zoom == 1.5f);
    std::vector<Presence> tmp2;
    auto ap = find(host.presences(), *a.peerId(), tmp2);
    CHECK(ap && ap->x == -30.f && ap->zoom == 0.5f);
    CHECK(find(a.presences(), *a.peerId(), tmp) == nullptr);  // own position is not echoed

    // A late joiner immediately sees where everyone already is.
    SessionClient b(GameTarget::GD2208, "B");
    b.connect("127.0.0.1", *port, host.roomKey());
    auto pumpAll3 = [&] { host.pump(); a.pump(); b.pump(); };
    CHECK(waitFor(pumpAll3, [&] {
        return b.state() == ClientState::Joined && find(b.presences(), SessionHost::kHostPeer, tmp) && find(b.presences(), *a.peerId(), tmp);
    }, 3000));

    // Moves arrive (latest wins); invalid values are never sent.
    std::this_thread::sleep_for(std::chrono::milliseconds(120));
    a.setLocalPresence(500.f, 600.f, 2.f);
    a.setLocalPresence(std::numeric_limits<float>::quiet_NaN(), 0.f, 1.f);
    CHECK(waitFor(pumpAll3, [&] {
        auto p = find(b.presences(), *a.peerId(), tmp);
        return p && p->x == 500.f;
    }, 3000));
    CHECK(a.state() == ClientState::Joined);

    // Leaving removes the marker for everyone.
    const auto aId = *a.peerId();
    a.disconnect();
    CHECK(waitFor([&] { host.pump(); b.pump(); }, [&] {
        return find(b.presences(), aId, tmp) == nullptr && find(host.presences(), aId, tmp) == nullptr;
    }, 3000));
    host.stop();
}

void testChatAndViewOnly() {
    SessionHost host(GameTarget::GD2208, "Host");
    auto port = host.start(0, true);
    CHECK(port.has_value());
    if (!port) return;
    SessionClient a(GameTarget::GD2208, "A");
    SessionClient b(GameTarget::GD2208, "B");
    a.connect("127.0.0.1", *port, host.roomKey());
    b.connect("127.0.0.1", *port, host.roomKey());
    std::vector<ChatMessage> hostLines, aLines, bLines;
    auto pumpAll = [&] {
        host.pump(); a.pump(); b.pump();
        for (auto& l : host.takeChat()) hostLines.push_back(l);
        for (auto& l : a.takeChat()) aLines.push_back(l);
        for (auto& l : b.takeChat()) bLines.push_back(l);
    };
    CHECK(waitFor(pumpAll, [&] { return a.state() == ClientState::Joined && b.state() == ClientState::Joined; }, 3000));

    // Chat: everyone gets the line once, with the sender's real id; control characters are stripped.
    a.sendChat("  hi\x01 all ");
    host.sendChat("welcome");
    CHECK(waitFor(pumpAll, [&] { return hostLines.size() == 2 && aLines.size() == 2 && bLines.size() == 2; }, 3000));
    bool fromA = false;
    for (auto& l : bLines) fromA = fromA || (l.peer == *a.peerId() && l.text == "hi all");
    CHECK(fromA);
    a.sendChat("   ");  // empty lines are never sent
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    pumpAll();
    CHECK(bLines.size() == 2);

    // View only: the player's edits are refused and undone; the roster says so.
    host.setViewOnly(*a.peerId(), true);
    CHECK(waitFor(pumpAll, [&] {
        for (auto& p : a.peers()) if (p.id == *a.peerId()) return p.viewOnly;
        return false;
    }, 3000));
    auto id = a.newId();
    CHECK(id.has_value());
    if (id) a.submitLocal(sync::Op::create(*id, sync::PropMap{{1, "1"}}));
    CHECK(waitFor(pumpAll, [&] { return a.replica() && a.replica()->view().find(*id) == nullptr && a.replica()->pending().empty(); }, 3000));
    CHECK(host.state().find(*id) == nullptr);
    host.setViewOnly(*a.peerId(), false);
    auto id2 = a.newId();
    if (id2) a.submitLocal(sync::Op::create(*id2, sync::PropMap{{1, "1"}}));
    CHECK(waitFor(pumpAll, [&] { return host.state().find(*id2) != nullptr; }, 3000));

    // Markers: A's "look here" reaches the host and B, with A's real id.
    a.sendMarker(120.f, 45.f);
    std::vector<Marker> hm, bm;
    CHECK(waitFor(pumpAll, [&] {
        for (auto& x : host.takeMarkers()) hm.push_back(x);
        for (auto& x : b.takeMarkers()) bm.push_back(x);
        return hm.size() == 1 && bm.size() == 1;
    }, 3000));
    CHECK(!bm.empty() && bm[0].peer == *a.peerId() && bm[0].x == 120.f);

    // Alerts: A's mass delete reaches the host and B with A's real id (the sender isn't echoed);
    // the host's own alert reaches everyone; a second one right away is dropped (anti-spam).
    a.sendAlert(AlertKind::MassDelete, 150);
    a.sendAlert(AlertKind::MassDelete, 999);
    host.sendAlert(AlertKind::UndoPlayer, 7, *a.peerId());
    std::vector<Alert> ha, aa, ba;
    CHECK(waitFor(pumpAll, [&] {
        for (auto& x : host.takeAlerts()) ha.push_back(x);
        for (auto& x : a.takeAlerts()) aa.push_back(x);
        for (auto& x : b.takeAlerts()) ba.push_back(x);
        return ha.size() >= 1 && aa.size() >= 1 && ba.size() >= 2;
    }, 3000));
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    pumpAll();
    for (auto& x : host.takeAlerts()) ha.push_back(x);
    for (auto& x : b.takeAlerts()) ba.push_back(x);
    CHECK(ha.size() == 1 && ha[0].peer == *a.peerId() && ha[0].kind == AlertKind::MassDelete && ha[0].count == 150);
    CHECK(aa.size() == 1 && aa[0].kind == AlertKind::UndoPlayer && aa[0].subject == *a.peerId() && aa[0].count == 7);
    CHECK(ba.size() == 2);
    CHECK(!decodeAlert(std::vector<std::uint8_t>{1, 0, 9, 0, 0, 0, 0, 0, 0}).has_value());  // unknown kind

    // History: every side counts who changed what.
    {
        auto tallyA = a.takeOpTally();
        auto tallyH = host.takeOpTally();
        CHECK(tallyH.contains(*a.peerId()) && tallyH[*a.peerId()].created >= 1);
        CHECK(tallyA.contains(*a.peerId()));
    }

    // Ban: B is removed and cannot come back; max players refuses extra players.
    const auto bId = *b.peerId();
    CHECK(host.ban(bId));
    CHECK(waitFor(pumpAll, [&] { return b.state() == ClientState::Kicked; }, 3000));
    SessionClient b2(GameTarget::GD2208, "B");
    b2.connect("127.0.0.1", host.port(), host.roomKey());
    CHECK(waitFor([&] { host.pump(); b2.pump(); }, [&] { return b2.state() == ClientState::Refused; }, 3000));
    CHECK(b2.refuseReason() == RefuseReason::Banned);
    // The ban list is kept (and can be restored / undone).
    auto bans = host.bans();
    CHECK(bans.size() == 1 && bans[0].name == "B");
    CHECK(host.unban(bans[0]) && host.bans().empty());
    host.setBans(bans);
    CHECK(host.bans().size() == 1);
    host.setMaxPlayers(1);  // A is already in
    SessionClient c(GameTarget::GD2208, "C");
    c.connect("127.0.0.1", host.port(), host.roomKey());
    CHECK(waitFor([&] { host.pump(); c.pump(); }, [&] { return c.state() == ClientState::Refused; }, 3000));
    CHECK(c.refuseReason() == RefuseReason::SessionFull);
    host.stop();
}

std::optional<PeerInfo> peerOf(const std::vector<PeerInfo>& peers, sync::PeerId id) {
    for (auto& p : peers) if (p.id == id) return p;
    return std::nullopt;
}

// Protocol v11: cursors, selections, spectators, co-hosts, object locks, timeline.
void testCollaborationExtras() {
    SessionHost host(GameTarget::GD2208, "Host");
    auto port = host.start(0, true);
    CHECK(port.has_value());
    if (!port) return;
    host.setMaxPlayers(2);
    SessionClient a(GameTarget::GD2208, "A");
    SessionClient b(GameTarget::GD2208, "B");
    SessionClient s(GameTarget::GD2208, "S");
    s.setSpectator(true);
    a.connect("127.0.0.1", *port, host.roomKey());
    b.connect("127.0.0.1", *port, host.roomKey());
    auto pumpAll = [&] { host.pump(); a.pump(); b.pump(); s.pump(); };
    CHECK(waitFor(pumpAll, [&] { return a.state() == ClientState::Joined && b.state() == ClientState::Joined; }, 3000));
    // A spectator still gets in when the room is full, and is shown as one (view only).
    s.connect("127.0.0.1", *port, host.roomKey());
    CHECK(waitFor(pumpAll, [&] { return s.state() == ClientState::Joined && peerOf(a.peers(), *s.peerId()); }, 3000));
    {
        auto sp = peerOf(a.peers(), *s.peerId());
        CHECK(sp && sp->role == PeerRole::Spectator && sp->viewOnly);
    }
    // A spectator's edit is refused and undone.
    auto sid = s.newId();
    if (sid) s.submitLocal(sync::Op::create(*sid, sync::PropMap{{1, "1"}}));
    CHECK(waitFor(pumpAll, [&] { return s.replica() && s.replica()->pending().empty() && s.replica()->view().find(*sid) == nullptr; }, 3000));
    CHECK(host.state().find(*sid) == nullptr);

    // Cursor travels with presence.
    std::vector<Presence> tmp;
    a.setLocalPresence(10.f, 20.f, 1.f, std::pair{33.f, 44.f});
    host.setLocalPresence(0.f, 0.f, 1.f, std::pair{-5.f, 6.f});
    CHECK(waitFor(pumpAll, [&] {
        auto p = find(b.presences(), *a.peerId(), tmp);
        if (!p || !p->cursor || p->cx != 33.f || p->cy != 44.f) return false;
        auto h = find(a.presences(), SessionHost::kHostPeer, tmp);
        return h && h->cursor && h->cx == -5.f;
    }, 3000));

    // Objects to work with.
    auto o1 = host.newId(), o2 = host.newId();
    host.submitLocal(sync::Op::create(o1, sync::PropMap{{1, "1"}, {2, "15"}, {3, "45"}}));
    host.submitLocal(sync::Op::create(o2, sync::PropMap{{1, "1"}, {2, "75"}, {3, "15"}}));
    CHECK(waitFor(pumpAll, [&] { return a.replica() && a.replica()->view().find(o2) && b.replica() && b.replica()->view().find(o2); }, 3000));

    // Selections: A's reaches the host, B and the spectator, not echoed back; leaving clears it.
    a.sendSelection({o1, o2});
    host.sendSelection({o2});
    CHECK(waitFor(pumpAll, [&] {
        auto bs = b.selections().find(*a.peerId());
        auto hs = host.selections().find(*a.peerId());
        auto ah = a.selections().find(SessionHost::kHostPeer);
        return bs != b.selections().end() && bs->second.size() == 2 && hs != host.selections().end() && ah != a.selections().end() && s.selections().contains(*a.peerId());
    }, 3000));
    CHECK(!a.selections().contains(*a.peerId()));
    // Clearing a selection is sent too.
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
    a.sendSelection({});
    CHECK(waitFor(pumpAll, [&] { return !b.selections().contains(*a.peerId()); }, 3000));

    // Locks: A locks o1; B's change to it is refused and undone; B can still change o2.
    a.requestLock({o1}, true);
    CHECK(waitFor(pumpAll, [&] {
        auto it = b.locks().find(o1);
        return it != b.locks().end() && it->second == *a.peerId() && host.locks().contains(o1);
    }, 3000));
    {
        sync::PropDiff d;
        d.changed.push_back({2, "999"});
        b.submitLocal(sync::Op::setProps(o1, d));
        b.submitLocal(sync::Op::setProps(o2, d));
    }
    CHECK(waitFor(pumpAll, [&] { return b.replica()->pending().empty(); }, 3000));
    CHECK(host.state().find(o1) && host.state().find(o1)->props.at(2) == "15");
    CHECK(host.state().find(o2) && host.state().find(o2)->props.at(2) == "999");
    CHECK(b.replica()->view().find(o1) && b.replica()->view().find(o1)->props.at(2) == "15");
    // The owner may still edit; B cannot unlock it; locking an unknown id does nothing.
    {
        sync::PropDiff d;
        d.changed.push_back({2, "30"});
        a.submitLocal(sync::Op::setProps(o1, d));
    }
    CHECK(waitFor(pumpAll, [&] { return host.state().find(o1)->props.at(2) == "30"; }, 3000));
    b.requestLock({o1, sync::NetId::make(999, 999)}, false);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    pumpAll();
    CHECK(host.locks().contains(o1) && host.locks().size() == 1);
    // A late joiner gets current locks and selections.
    host.setMaxPlayers(4);
    host.sendSelection({o1});
    SessionClient c(GameTarget::GD2208, "C");
    c.connect("127.0.0.1", *port, host.roomKey());
    auto pump5 = [&] { pumpAll(); c.pump(); };
    CHECK(waitFor(pump5, [&] { return c.state() == ClientState::Joined && c.locks().contains(o1) && c.selections().contains(SessionHost::kHostPeer); }, 3000));
    // A leaving releases their locks for everyone.
    const auto aId = *a.peerId();
    a.disconnect();
    CHECK(waitFor([&] { host.pump(); b.pump(); c.pump(); s.pump(); }, [&] {
        return host.locks().empty() && b.locks().empty() && c.locks().empty() && !b.selections().contains(aId);
    }, 3000));
    // The host may lock anything and unlock anyone's.
    host.lockObjects({o2}, true);
    CHECK(waitFor([&] { host.pump(); b.pump(); c.pump(); }, [&] { return b.locks().contains(o2) && b.locks().at(o2) == SessionHost::kHostPeer; }, 3000));
    host.lockObjects({o2}, false);
    CHECK(waitFor([&] { host.pump(); b.pump(); c.pump(); }, [&] { return !b.locks().contains(o2); }, 3000));

    // Co-host: only a co-host's Manage works, and never against the host or another co-host.
    const auto bId = *b.peerId(), cId = *c.peerId();
    auto pumpBC = [&] { host.pump(); b.pump(); c.pump(); s.pump(); };
    c.sendManage(ManageAction::ViewOnlyOn, bId);  // C is not a co-host
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    pumpBC();
    CHECK(!peerOf(host.peers(), bId)->viewOnly);
    host.setCoHost(bId, true);
    CHECK(host.isCoHost(bId));
    CHECK(waitFor(pumpBC, [&] { auto p = peerOf(c.peers(), bId); return p && p->role == PeerRole::CoHost; }, 3000));
    b.sendManage(ManageAction::Kick, SessionHost::kHostPeer);  // ignored
    b.sendManage(ManageAction::ViewOnlyOn, cId);
    CHECK(waitFor(pumpBC, [&] { auto p = peerOf(c.peers(), cId); return p && p->viewOnly; }, 3000));
    b.sendManage(ManageAction::ViewOnlyOff, cId);
    CHECK(waitFor(pumpBC, [&] { auto p = peerOf(c.peers(), cId); return p && !p->viewOnly; }, 3000));
    b.sendManage(ManageAction::Kick, *s.peerId());
    CHECK(waitFor(pumpBC, [&] { return s.state() == ClientState::Kicked; }, 3000));
    CHECK(host.state().find(o1) != nullptr);

    // Timeline: every side records the sequenced ops in order, with positions.
    {
        auto th = host.takeTimeline();
        auto tb = b.takeTimeline();
        CHECK(th.size() >= 4);
        CHECK(!th.empty() && th[0].target == o1 && th[0].hasPos && th[0].x == 15.f && th[0].y == 45.f);
        CHECK(tb.size() >= 3);
        CHECK(host.takeTimeline().empty());
        std::vector<TimelineOp> cap;
        for (std::size_t i = 0; i < kMaxTimeline + 5; ++i) recordTimeline(cap, sync::Op::erase(o1));
        CHECK(cap.size() <= kMaxTimeline);
    }
    // Malformed v11 messages are rejected.
    CHECK(!decodeManage(std::vector<std::uint8_t>{9, 0, 1}).has_value());
    CHECK(!decodeSelection(std::vector<std::uint8_t>{1}).has_value());
    host.stop();
}

void testZonesAndNotes() {
    SessionHost host(GameTarget::GD2208, "Host");
    host.setAccountId(1);
    auto port = host.start(0, true);
    CHECK(port.has_value());
    SessionClient a(GameTarget::GD2208, "Ann"), b(GameTarget::GD2208, "Bob");
    a.setAccountId(2);
    b.setAccountId(3);
    a.connect("127.0.0.1", *port, host.roomKey());
    b.connect("127.0.0.1", *port, host.roomKey());
    auto pump = [&] { host.pump(); a.pump(); b.pump(); };
    auto rest = [&](int ms) { waitFor(pump, [] { return false; }, ms); };
    CHECK(waitFor(pump, [&] { return a.board() && b.board() && a.state() == ClientState::Joined && b.state() == ClientState::Joined; }, 5000));
    a.requestBoard({BoardAction::AddZone, 0, 1000.f, 300.f, ""});
    CHECK(waitFor(pump, [&] { return b.board()->zones.size() == 1; }, 3000));
    CHECK(b.board()->zones[0].owner == *a.peerId() && b.board()->zones[0].name == "Ann" && b.board()->zones[0].x0 == 300.f);
    // Bob can't build there, nor move something into it; outside he can. The host and Ann can.
    auto in = *b.newId(), out = *b.newId(), mine = *a.newId();
    b.submitLocal(sync::Op::create(in, {{1, "1"}, {2, "500"}, {3, "15"}}));
    b.submitLocal(sync::Op::create(out, {{1, "1"}, {2, "100"}, {3, "15"}}));
    a.submitLocal(sync::Op::create(mine, {{1, "1"}, {2, "510"}, {3, "15"}}));
    CHECK(waitFor(pump, [&] { return host.state().find(out) && host.state().find(mine) && b.replica()->view().find(mine); }, 3000));
    rest(200);
    CHECK(!host.state().find(in) && !b.replica()->view().find(in));
    CHECK(b.takeZoneRefusals() == 1);
    b.submitLocal(sync::Op::setProps(out, {{{2, "600"}}, {}}));
    b.submitLocal(sync::Op::erase(mine));
    CHECK(waitFor(pump, [&] { return b.takeZoneRefusals() > 0 && host.state().find(mine) != nullptr; }, 3000));
    rest(150);
    CHECK(host.state().find(out)->props.at(2) == "100" && b.replica()->view().find(mine) != nullptr);
    // Nobody makes a zone over someone else's, and only the owner or the host removes it.
    b.requestBoard({BoardAction::AddZone, 0, 900.f, 1400.f, ""});
    rest(250);
    const auto zone = a.board()->zones[0].id;
    b.requestBoard({BoardAction::RemoveZone, zone, 0, 0, ""});
    rest(250);
    b.requestBoard({BoardAction::AddNote, 0, 500.f, 60.f, "More glow here"});
    CHECK(waitFor(pump, [&] { return a.board()->notes.size() == 1; }, 3000));
    CHECK(a.board()->zones.size() == 1 && a.board()->notes[0].text == "More glow here" && !a.board()->notes[0].done);
    rest(250);
    a.requestBoard({BoardAction::NoteDone, a.board()->notes[0].id, 0, 0, ""});
    CHECK(waitFor(pump, [&] { return b.board()->notes[0].done; }, 3000));
    // Kept for another day: accounts find their zones again.
    auto kept = decodeBoard(encode(host.board()));
    CHECK(kept && *kept == host.board());
    host.loadBoard(*kept);
    CHECK(host.board().zones[0].owner == *a.peerId());
    // The owner leaves: the zone stays, but it stops nobody.
    a.disconnect();
    CHECK(waitFor(pump, [&] { return host.peers().size() == 2; }, 3000));
    auto later = *b.newId();
    b.submitLocal(sync::Op::create(later, {{1, "1"}, {2, "500"}, {3, "15"}}));
    CHECK(waitFor(pump, [&] { return host.state().find(later) != nullptr; }, 3000));
    CHECK(host.changeBoard({BoardAction::RemoveZone, zone, 0, 0, ""}) && host.board().zones.empty());
    CHECK(!decodeBoard(std::vector<std::uint8_t>{200}).has_value() && !decodeBoardRequest(std::vector<std::uint8_t>{9}).has_value());
    host.stop();
}

} // namespace

void runPresenceTests() {
    testZonesAndNotes();
    testPresence();
    testChatAndViewOnly();
    testCollaborationExtras();
}
