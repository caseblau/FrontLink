#include "operation_system.h"
#include "file_transfer.h"
#include "lobby_system.h"
#include "../session.h"
#include "../../core/log.h"

namespace fl {

static u32 offer_file_id(u32 epoch) { return 0x03000000u | (epoch & 0xffffff); }
static u32 moves_file_id(u32 epoch) { return 0x04000000u | (epoch & 0xffffff); }
static const double kSettle = 4.0;          // the map has been up this long: the game is done setting it up
static const double kTurnRuns = 12.0;       // a turn the game carries out itself: no copy of the map before this
static const double kBattlesSteady = 3.0;
static const double kHearFirst = 5.0;       // a player who has just (re)joined: he says which map he is on before one is sent
static const double kTurnFix = 6.0;         // after the turn was ended: the save is first looked at
static const double kTurnRecheck = 2.0;     // the turn not carried out yet: looked at again this much later
static const double kTurnLimit = 90.0;      // ...until this long after it was ended (then the tags go back regardless)

void OperationSystem::on_start(Session &s)
{
    session_ = &s;
    host_ = s.is_host();
    if (auto *ft = s.system<FileTransferSystem>())
        ft->listen([this, &s](int from, u32 id, const std::string &name, std::vector<u8> &data) {
            if (!access_) return;
            if (s.is_client() && from == kHostSlot && (id >> 24) == 3) {
                // the file may be complete before its offer message is (different channels): kept for it
                early_id_ = id;
                early_file_ = data;
                if (have_offer_ && id == offer_.file_id) load_offer();
            } else if (s.is_host() && from == partner_slot_ && stage_ == Stage::Collecting && id == moves_file_id(epoch_)) {
                (void)name;
                merge(s, data);
            }
        });
}

void OperationSystem::load_offer()
{
    if (loading_ || !have_offer_ || early_id_ != offer_.file_id) return;
    std::vector<u8> data;
    data.swap(early_file_);
    early_id_ = 0;
    if (offer_.epoch == map_epoch_ || !opsave::is_save(data) || !opsave::safe_file_name(offer_.file)) return;
    OpCarry c;
    c.stage = offer_.view_only ? OpCarry::View : OpCarry::Given;
    c.epoch = offer_.epoch;
    FL_INFO("operation: the host's map %u is here (%s, %zu KB, %s) - loading it", offer_.epoch, offer_.file.c_str(),
            data.size() / 1024, offer_.view_only ? "to look at while the turn's battles are fought" : "to give orders on");
    loading_ = access_->reload(offer_.file, data, c, true);
    if (loading_) stats_.maps_loaded++;
    else FL_WARN("operation: the host's map could not be loaded");
}

bool OperationSystem::operation_mode(Session &s) const
{
    auto *lobby = s.system<LobbySystem>();
    return lobby && lobby->state().mode == LobbyMode::Operation;
}

// operations are for two: the host and the first other player
int OperationSystem::partner(Session &s) const
{
    std::vector<int> slots = s.remote_slots();
    int best = -1;
    for (int slot : slots) if (best < 0 || slot < best) best = slot;
    return best;
}

void OperationSystem::resume(const OpCarry &c)
{
    if (c.stage == OpCarry::Given || c.stage == OpCarry::View) {
        map_epoch_ = c.epoch;
        map_view_ = c.stage == OpCarry::View;
        moves_sent_ = loading_ = have_offer_ = my_done_ = host_done_ = false;
    } else if (c.stage == OpCarry::EndTurn || c.stage == OpCarry::FixTags) {
        stage_ = c.stage == OpCarry::EndTurn ? Stage::EndTurn : Stage::FixTags;
        epoch_ = c.epoch ? c.epoch : 1;
        fix_at_ = 0;
        ran_at_ = -1;
        my_done_ = false;
        offered_epoch_ = 0;
    } else if (c.epoch) {
        epoch_ = c.epoch;
        stage_ = Stage::Idle;
        my_done_ = false;
        offered_epoch_ = 0;
    }
    status_dirty_ = true;
}

void OperationSystem::on_player_joined(Session &s, int slot, bool)
{
    status_dirty_ = true;
    if (s.is_host() && slot == partner(s)) {
        partner_slot_ = slot;
        partner_ = OpStatusMsg();
        partner_heard_ = false;
        partner_at_ = s.now();
        offered_at_ = -100;
    }
}

void OperationSystem::on_player_left(Session &s, int slot)
{
    if (!s.is_host() || slot != partner_slot_) return;
    partner_slot_ = -1;
    partner_ = OpStatusMsg();
    if (stage_ == Stage::Collecting) {
        stage_ = Stage::Idle;
        my_done_ = false;
        note_ = "The other player left - next turn ends the turn without him.";
        FL_WARN("operation: the other player's game is gone; the turn is not ended for him");
    }
}

void OperationSystem::send_status(Session &s, int to)
{
    OpStatusMsg st;
    st.epoch = host_ ? epoch_ : map_epoch_;
    st.on_map = access_ && access_->on_map() && !loading_;
    st.done = my_done_;
    s.send_msg(to, CH_EVENTS, MSG_OP_STATUS, st);
}

bool OperationSystem::on_message(Session &s, int from, const ReceivedMessage &m)
{
    switch (m.type) {
    case MSG_OP_OFFER: {
        OpOfferMsg o;
        if (!s.is_client() || from != kHostSlot || !decode(m.data, o)) return true;
        if (o.file_id != offer_file_id(o.epoch) || !opsave::safe_file_name(o.file)) { stats_.refused++; return true; }
        offer_ = o;
        have_offer_ = true;
        if (access_) load_offer();
        return true;
    }
    case MSG_OP_STATUS: {
        OpStatusMsg st;
        if (!decode(m.data, st)) return true;
        if (s.is_client() && from == kHostSlot) {
            host_done_ = st.done && st.epoch == map_epoch_;
        } else if (s.is_host() && from == partner_slot_) {
            partner_ = st;
            partner_heard_ = true;
            if (st.epoch != epoch_) partner_.done = false;     // done with an old copy counts for nothing
        }
        return true;
    }
    case MSG_OP_COLLECT: {
        OpEpochMsg e;
        if (!s.is_client() || from != kHostSlot || !decode(m.data, e) || !access_) return true;
        if (e.epoch != map_epoch_ || map_view_ || moves_sent_) return true;
        std::string file;
        std::vector<u8> save;
        if (!access_->save(file, save) || !opsave::safe_file_name(file)) {
            FL_WARN("operation: this player's map could not be saved - the host ends the turn without his moves");
            return true;
        }
        OpEpochMsg back;
        back.epoch = map_epoch_;
        back.file_id = moves_file_id(map_epoch_);
        s.send_msg(kHostSlot, CH_EVENTS, MSG_OP_MOVES, back);
        s.system<FileTransferSystem>()->send_file(s, kHostSlot, back.file_id, file, std::move(save));
        moves_sent_ = true;
        stats_.moves_sent++;
        FL_INFO("operation: this player's moves go to the host (%s)", file.c_str());
        return true;
    }
    case MSG_OP_MOVES: {
        OpEpochMsg e;
        if (!s.is_host() || from != partner_slot_ || !decode(m.data, e)) return true;
        if (e.epoch != epoch_ || e.file_id != moves_file_id(epoch_)) stats_.refused++;
        return true;                // the file itself is taken by the listener
    }
    }
    return false;
}

void OperationSystem::give(Session &s, int slot, double now)
{
    std::string file;
    std::vector<u8> save;
    offered_at_ = now;
    // an older state still on its way, or waiting to go: the newest one does not stand in line behind it
    if (offered_epoch_ && offered_epoch_ != epoch_) s.system<FileTransferSystem>()->stop_sending(s, slot, offer_file_id(offered_epoch_));
    if (s.system<FileTransferSystem>()->sending(slot, offer_file_id(epoch_))) return;      // (a slow line: still on its way)
    // this state of the operation was handed over already: the same copy again (a new save would be another base for
    // the merge - the host's moves since would look like the other player's, and his first orders would be skipped)
    if (offered_epoch_ == epoch_ && !base_.empty()) {
        OpOfferMsg o;
        o.epoch = epoch_;
        o.turns = opsave::turns(base_);
        o.file_id = offer_file_id(epoch_);
        o.view_only = view_only_;
        o.file = file_;
        s.send_msg(slot, CH_EVENTS, MSG_OP_OFFER, o);
        s.system<FileTransferSystem>()->send_file(s, slot, o.file_id, file_, base_);
        offered_to_ = slot;
        stats_.again++;
        FL_INFO("operation: map %u again for %s (his game is on map %u)", epoch_, s.player_name(slot).c_str(), partner_.epoch);
        return;
    }
    if (!access_->save(file, save) || !opsave::safe_file_name(file)) {
        note_ = "The operation could not be saved.";
        return;
    }
    std::string op = opsave::operation_name(save);
    opsave::Known known;
    known.parse(access_->note("known_" + op), op);
    u32 changed = 0, identified = 0;
    if (!opsave::mirror(save, sidecar_, &changed, &known, &identified)) {
        note_ = "This operation cannot be handed over.";
        FL_WARN("operation: %s has no formations to hand over", file.c_str());
        return;
    }
    access_->set_note("known_" + op, known.text());
    battles_at_give_ = access_->battles_pending();
    battles_moved_at_ = -1;
    const int phase = opsave::turn_phase(save);
    view_only_ = phase != 0 || battles_at_give_;
    base_ = save;
    file_ = file;
    OpOfferMsg o;
    o.epoch = epoch_;
    o.turns = opsave::turns(save);
    o.file_id = offer_file_id(epoch_);
    o.view_only = view_only_;
    o.file = file;
    s.send_msg(slot, CH_EVENTS, MSG_OP_OFFER, o);
    s.system<FileTransferSystem>()->send_file(s, slot, o.file_id, file, save);
    offered_epoch_ = epoch_;
    offered_to_ = slot;
    note_.clear();
    stats_.offers++;
    FL_INFO("operation: map %u for %s%s: %s, %zu KB, turn %u, phase %d, the turn's battles %s, %u structs turned round, %u of the host's groups identified for him",
            epoch_, s.player_name(slot).c_str(), view_only_ ? " to look at" : "", file.c_str(), save.size() / 1024, o.turns, phase,
            battles_at_give_ ? "are on" : "are not on", changed, identified);
}

void OperationSystem::merge(Session &s, std::vector<u8> &theirs)
{
    std::string file;
    std::vector<u8> mine;
    stage_ = Stage::Idle;
    my_done_ = false;
    if (!access_->save(file, mine)) {
        FL_WARN("operation: the host's own map could not be saved; the turn ends without %s's moves", s.player_name(partner_slot_).c_str());
        access_->end_turn();
        return;
    }
    opsave::MergeResult r;
    if (!opsave::merge_turn(mine, base_, theirs, sidecar_, r) || opsave::operation_id(file, opsave::operation_name(mine)).empty()) {
        FL_WARN("operation: %s's moves could not be merged; the turn ends without them", s.player_name(partner_slot_).c_str());
        access_->end_turn();
        return;
    }
    access_->set_note("sidecar", sidecar_.text());
    access_->set_note("sidecar_op", opsave::operation_name(mine));      // (the tags may go back only after a battle)
    u32 led = opsave::all_player_led(mine);
    stats_.merges++;
    stats_.merge_cells += r.cells;
    stats_.merge_orders += r.orders;
    FL_INFO("operation: %s's moves are in (%u orders, %u values%s, %u of his structs player-led for the turn); restarting to end the turn",
            s.player_name(partner_slot_).c_str(), r.orders, r.cells, r.reversed ? ", merged into his save" : "", led);
    OpCarry c;
    c.stage = OpCarry::EndTurn;
    c.epoch = epoch_;
    if (!access_->reload(file, mine, c, false)) {
        FL_WARN("operation: the merged operation could not be loaded; the turn ends without the other player's moves");
        access_->end_turn();
    }
}

bool OperationSystem::takes_next_turn() const
{
    if (!session_ || !access_ || !operation_mode(*session_)) return false;
    if (!host_) return map_epoch_ != 0;                     // on a copy of the host's operation: never the game's own turn
    if (stage_ != Stage::Idle) return true;                 // the turn is being ended already
    if (without_partner_) return false;
    return partner_slot_ >= 0 && partner_.on_map && partner_.epoch == epoch_ && offered_epoch_ == epoch_ && !view_only_;
}

bool OperationSystem::next_turn_pressed()
{
    if (!takes_next_turn()) return true;                    // nobody else moves: the control does what it always does
    if (host_ ? stage_ != Stage::Idle : (map_view_ || moves_sent_ || loading_)) return false;
    my_done_ = !my_done_;
    status_dirty_ = true;
    FL_INFO("operation: %s %s", host_ ? "the host" : "this player", my_done_ ? "has ended the turn" : "goes on giving orders");
    return false;
}
void OperationSystem::turn_ran()
{
    if (!host_) return;
    epoch_ = (epoch_ + 1) & 0xffffff;
    if (!epoch_) epoch_ = 1;
    my_done_ = false;
    partner_.done = false;
    without_partner_ = false;
    ran_at_ = now_;
    status_dirty_ = true;
    FL_INFO("operation: the operation moves on to state %u", epoch_);
    stats_.turns++;
}

bool OperationSystem::blocks_map() const
{
    if (!host_) return map_epoch_ && (moves_sent_ || loading_ || map_view_);    // (a copy to look at: no orders, no battle started on it)
    // (after a battle the tags may still have to go back: the menus in between keep their clicks)
    return stage_ != Stage::Idle && (!access_ || access_->on_map());
}

std::string OperationSystem::status() const
{
    if (!session_ || !operation_mode(*session_)) return "";
    if (!host_) {
        if (loading_) return "Loading the host's map...";
        if (!map_epoch_) return have_offer_ ? "Receiving the host's map..." : "Waiting for the host's operational map";
        if (have_offer_ && offer_.epoch != map_epoch_) {
            FileTransferSystem::Progress p;
            auto *ft = session_->system<FileTransferSystem>();
            const bool coming = ft && ft->receiving(kHostSlot, offer_.file_id, &p) && p.size;
            return "The host's newest map is on its way" + (coming ? " (" + std::to_string((u64)p.done * 100 / p.size) + "%)" : std::string());
        }
        if (map_view_) return "The host fights the turn's battles - this map is to look at, you give orders when they are over";
        if (moves_sent_) return "Your moves went to the host - he carries the turn out";
        if (my_done_) return host_done_ ? "Both have ended the turn" : "Turn ended - waiting for the host (next turn again takes it back)";
        return host_done_ ? "The host has ended the turn - give your orders, then next turn" : "";
    }
    if (!note_.empty()) return note_;
    switch (stage_) {
    case Stage::Collecting: return "Fetching the other player's moves...";
    case Stage::EndTurn: case Stage::FixTags: return "Carrying the turn out with both players' moves...";
    default: break;
    }
    if (partner_slot_ < 0) return "Operation: waiting for the other player";
    if (partner_.epoch != epoch_ || !partner_.on_map) return "The other player is loading the map...";
    if (my_done_) return partner_.done ? "Both have ended the turn" : "Turn ended - waiting for the other player";
    return partner_.done ? "The other player has ended the turn" : "";
}

void OperationSystem::net_tick(Session &s, double now)
{
    now_ = now;
    if (!access_ || paused_ || !operation_mode(s)) return;
    bool on = access_->on_map();
    if (!on) map_since_ = -1;
    else if (map_since_ < 0) map_since_ = now;
    bool settled = on && now - map_since_ > kSettle;

    // status: on change, and every few seconds (a restarted game needs to hear it)
    int to = host_ ? partner_slot_ : (s.connected() ? kHostSlot : -1);
    if (on != last_on_) { last_on_ = on; status_dirty_ = true; }
    if (to >= 0 && (status_dirty_ || now - status_at_ > 3)) {
        send_status(s, to);
        status_dirty_ = false;
        status_at_ = now;
    }
    if (!host_) return;

    switch (stage_) {
    case Stage::EndTurn:                    // restarted on the merged save: end the turn there
        if (!settled) return;
        {
            // the turn as it stands, to know from the save when the game has carried it out (MiusPlayer waited a fixed
            // 6 s: a big operation's turn can take longer, and the tags put back early would be lost to the turn)
            std::string f;
            std::vector<u8> before;
            turns_before_ = 0;
            phase_before_ = -1;
            if (access_->save(f, before)) {
                turns_before_ = opsave::turns(before);
                phase_before_ = opsave::turn_phase(before);
            }
        }
        FL_INFO("operation: ending the turn with both players' moves (turn %u)", turns_before_);
        if (!access_->end_turn()) FL_WARN("operation: the turn could not be ended from here");
        stage_ = Stage::FixTags;
        fix_at_ = now + kTurnFix;
        fix_until_ = now + kTurnLimit;
        return;
    case Stage::FixTags: {                  // the turn has been carried out: who commands what goes back
        if (!fix_at_) fix_at_ = now + kTurnFix;
        if (!fix_until_) fix_until_ = now + kTurnLimit;
        if (now < fix_at_ || !settled) return;             // (a new program, after a battle: the map has to be set up first)
        opsave::Sidecar side;
        std::string file;
        std::vector<u8> save;
        bool saved = access_->save(file, save);
        // carried out: the turn's number has gone up, or its phase changed (its battles are pending). Not known (a
        // restarted program, or no save before): as before, after kTurnFix.
        if (saved && turns_before_ && opsave::turns(save) <= turns_before_ && opsave::turn_phase(save) == phase_before_) {
            if (now < fix_until_) {
                if (!turn_waits_++) FL_INFO("operation: the turn is still being carried out - the tags wait for it");
                fix_at_ = now + kTurnRecheck;
                return;
            }
            FL_WARN("operation: the save still shows turn %u %.0f s after it was ended - the tags go back now", turns_before_, kTurnLimit);
        } else if (saved && turns_before_) {
            FL_INFO("operation: the turn has been carried out (turn %u, phase %d; looked at %u more times)", opsave::turns(save),
                    opsave::turn_phase(save), turn_waits_);
        }
        stage_ = Stage::Idle;
        turns_before_ = 0;
        turn_waits_ = 0;
        fix_until_ = 0;
        if (!side.parse(access_->note("sidecar")) || !saved) {
            FL_WARN("operation: the command tags could not be put back after the turn");
            return;
        }
        std::string of = access_->note("sidecar_op");
        if (!of.empty() && of != opsave::operation_name(save)) {
            FL_WARN("operation: the command tags kept are of %s, not of this operation - left alone", of.c_str());
            return;
        }
        u32 n = opsave::restore_tags(save, side), total, seen, known;
        opsave::knowledge(save, total, seen, known);
        // what the other player's groups fought this turn: identified for him from now on
        std::string op = opsave::operation_name(save);
        opsave::Known k;
        k.parse(access_->note("known_" + op), op);
        u32 added = opsave::learn_fought(save, k);
        access_->set_note("known_" + op, k.text());
        access_->set_note("sidecar", "");
        access_->set_note("sidecar_op", "");
        FL_INFO("operation: turn carried out; %u structs back with their own tags; the host sees %u of the other player's %u groups; "
                "%u more of the host's identified for him; reloading", n, seen, total, added);
        OpCarry c;
        c.epoch = epoch_;
        access_->reload(file, save, c, false);
        return;
    }
    case Stage::Collecting: {
        // (the wait starts again while his save is still coming)
        auto *ft = s.system<FileTransferSystem>();
        if (ft && partner_slot_ >= 0 && ft->receiving(partner_slot_, moves_file_id(epoch_))) collect_at_ = now;
        if (now - collect_at_ > 120) {
            FL_WARN("operation: no moves from the other player in two minutes - next turn ends the turn without him");
            stage_ = Stage::Idle;
            my_done_ = false;
            without_partner_ = true;
            note_ = "No moves came from the other player - next turn ends the turn without him.";
        }
        return;
    }
    case Stage::Idle:
        break;
    }
    if (partner_slot_ < 0) partner_slot_ = partner(s);
    if (partner_slot_ < 0 || !settled) return;
    // the operation moved on by itself (its battles began or ended): the other player's copy is of the past
    if (offered_epoch_ != epoch_ || battles_at_give_ == access_->battles_pending()) battles_moved_at_ = -1;
    else if (battles_moved_at_ < 0) battles_moved_at_ = now;
    else if (now - battles_moved_at_ >= kBattlesSteady) {
        FL_INFO("operation: the turn's battles %s - a new map for the other player", battles_at_give_ ? "are over" : "have begun");
        turn_ran();
        ran_at_ = -1;
    }
    if (ran_at_ >= 0 && now - ran_at_ < kTurnRuns) return;     // (a save now would still be the turn before)
    if (!partner_heard_ && now - partner_at_ < kHearFirst) return;      // (he may have this state: his program restarts to load it)
    // a copy for the other player: he has none of this state (again after 30 s, should it not arrive)
    if (partner_.epoch != epoch_ && (offered_epoch_ != epoch_ || offered_to_ != partner_slot_ || now - offered_at_ > 30))
        give(s, partner_slot_, now);
    // both have ended the turn: his moves are fetched (no clock runs on either player)
    if (my_done_ && partner_.done && partner_.on_map && partner_.epoch == epoch_ && !view_only_) {
        OpEpochMsg e;
        e.epoch = epoch_;
        e.file_id = moves_file_id(epoch_);
        s.send_msg(partner_slot_, CH_EVENTS, MSG_OP_COLLECT, e);
        stage_ = Stage::Collecting;
        collect_at_ = now;
        FL_INFO("operation: both players have ended the turn - fetching %s's moves", s.player_name(partner_slot_).c_str());
    }
}

}  // namespace fl
