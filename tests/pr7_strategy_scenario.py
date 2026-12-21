"""Three-player strategy match over the real dedicated server transport."""

import time


def run(client_factory, wait, ready):
    a, b, c, spectator = (client_factory() for _ in range(4))
    for client in (a, b, c, spectator):
        wait(lambda: ready(client))

    def request(client, command, matches=lambda _: True):
        client.replies.clear()
        client.send(('4X|' + command).encode('ascii'))
        wait(lambda: any(matches(reply) for reply in client.replies))
        return next(reply for reply in client.replies if matches(reply))

    assert request(a, 'CREATE|0|0|2')['code'] == 'bad_config'
    assert request(spectator, 'LIST')['rooms'] == []
    lobby = request(a, 'CREATE|1|0|3')
    room = lobby['room']
    assert lobby['phase'] == 0 and lobby['you'] == 0 and lobby['board'] == ''
    assert request(a, 'CREATE|1|0|3')['room'] == room
    assert request(spectator, 'LIST')['rooms'] == [[room, 1, 0, 1, 3]]
    assert request(b, f'JOIN|{room}')['you'] == 1
    start = request(c, f'JOIN|{room}')
    assert start['phase'] == 1 and start['you'] == 2 and start['active'] == 0
    assert request(spectator, f'JOIN|{room}')['code'] == 'room_closed'
    assert request(spectator, f'STATE|{room}')['code'] == 'not_joined'
    assert request(spectator, 'LIST')['rooms'] == []
    other_room = request(spectator, 'CREATE|0|1|3')['room']
    assert other_room != room
    assert request(spectator, f'CHAT|{other_room}|0')['type'] == 'no_chat'

    def state(client):
        return request(client, f'STATE|{room}')

    def act(client, command, result='ok', turn=None):
        before = state(client)
        seq = before['ack'] + 1
        token = before['turn'] if turn is None else turn
        message = f'ACT|{room}|{seq}|{token}|{command}'
        after = request(client, message, lambda reply: reply.get('ack') == seq)
        assert after['result'] == result, (command, after)
        return after, message

    def tile(snapshot, cell):
        return snapshot['board'][cell * 5:cell * 5 + 5]

    def unit(snapshot, key):
        return next((unit for unit in snapshot['units'] if unit[0] == key), None)

    assert tile(start, 0) == '?????' and unit(start, 0) is None
    act(a, 'MOVE|2|13', 'bad_unit')
    act(b, 'END', 'not_your_turn')
    act(a, 'MOVE|1|48', 'range')
    act(a, 'BUILD|45|0', 'hidden')
    act(a, 'RESEARCH|1', 'prerequisite')
    act(a, 'UPGRADE|1', 'prerequisite')
    built, duplicate = act(a, 'BUILD|1|1')
    assert tile(built, 1)[2] == 'l' and built['gold'] == 7
    assert request(a, duplicate)['gold'] == 7
    assert request(a, f'ACT|{room}|{built["ack"] + 2}|{built["turn"]}|END')['ack'] == built['ack']
    paved, _ = act(a, 'TERRAIN|1|0')
    assert tile(paved, 1)[3] == 'r'
    act(a, 'RESEARCH|0')
    act(a, 'DIPLO|2|2')
    assert state(c)['offers'][0] == 2
    act(a, 'MOVE|0|7')
    act(a, 'MOVE|1|2')
    act(a, 'MOVE|1|3')
    act(a, 'MOVE|1|4')
    before_war, _ = act(a, 'END')
    previous_turn = before_war['turn'] - 1

    msg = 'Союз?'.encode('utf-8').hex()
    b_before = state(b)
    malformed = f'SAY|{room}|{b_before["ack"] + 1}|eda080'
    rejected = request(b, malformed)
    assert rejected['result'] == 'bad_chat' and rejected['chat'] == 0
    say = f'SAY|{room}|{rejected["ack"] + 1}|{msg}'
    assert request(b, say)['chat'] == 1
    assert request(b, say)['chat'] == 1
    delivered = request(c, f'CHAT|{room}|0')
    assert delivered == {'type': 'chat', 'room': room, 'id': 1, 'from': 1, 'hex': msg}
    assert request(c, f'CHAT|{room}|1')['type'] == 'no_chat'
    assert request(spectator, f'CHAT|{room}|0')['code'] == 'not_joined'
    act(b, 'END', 'stale_turn', previous_turn)
    act(b, 'END')

    act(c, 'DIPLO|0|2')
    allied = state(c)
    assert allied['relations'][0] == 2 and tile(allied, 0) != '?????' and unit(allied, 0)
    act(c, 'BUILD|46|1')
    act(c, 'RESEARCH|0')
    act(c, 'MOVE|5|39')
    act(c, 'MOVE|5|32')
    treaty, _ = act(c, 'DIPLO|3|2')
    assert treaty['relations'][3] == 2
    act(c, 'END')

    next_round = state(a)
    assert next_round['round'] == 2 and next_round['event'] in (1, 2, 3, 4)
    act(a, 'ATTACK|1|5', 'no_enemy')
    act(a, 'DIPLO|1|1')
    health, _ = act(a, 'ATTACK|1|5')
    assert unit(health, 3)[3] == 6 and unit(health, 3)[4] == -1
    act(a, 'END')
    act(b, 'END')
    # A disaster may destroy C's only lab. The bridge remains available next round.
    if state(c)['science'] >= 5:
        act(c, 'RESEARCH|1')
    act(c, 'DIPLO|3|1')
    hit_neutral, _ = act(c, 'ATTACK|5|31')
    assert unit(hit_neutral, 6)[3] < 10
    congress, _ = act(c, 'END')
    assert congress['phase'] == 2 and congress['proposal'] in (1, 2)
    act(a, 'VOTE|1')
    act(a, 'VOTE|1', 'already_voted')
    act(b, 'VOTE|0')
    passed, _ = act(c, 'VOTE|1')
    assert passed['round'] == 3 and passed['lastVote'] == 1
    assert passed['policies'] == (1 << (congress['proposal'] - 1))

    act(a, 'ATTACK|1|5')
    victory, _ = act(a, 'ATTACK|1|5')
    assert unit(victory, 3) is None
    act(a, 'RESEARCH|1')
    flattened, _ = act(a, 'TERRAIN|7|2')
    assert tile(flattened, 7)[0] == 'p'
    act(a, 'END')
    act(b, 'END')
    if not state(c)['tech'] & 2:
        act(c, 'RESEARCH|1')
    bridge, _ = act(c, 'TERRAIN|25|1')
    assert tile(bridge, 25)[3] == 'b'
    act(c, 'MOVE|5|25')
    act(c, 'MOVE|5|24', 'guarded')
    act(c, 'END')

    # Finish the regular match by completing round six, including the second congress.
    upgraded = False
    for current_round in range(4, 7):
        for player in (a, b, c):
            current = state(player)
            assert current['round'] == current_round
            if player is a and not upgraded and current['science'] >= 6 and current['gold'] >= 5:
                act(a, 'RESEARCH|2')
                improved, _ = act(a, 'UPGRADE|0')
                assert unit(improved, 0)[3] == 13 and unit(improved, 0)[5] == 2
                upgraded = True
            if player is c and current_round == 4:
                act(c, 'MOVE|5|32')
                act(c, 'ATTACK|5|31')
            if player is c and current_round == 5:
                defeated, _ = act(c, 'ATTACK|5|31')
                assert unit(defeated, 6) is None
                act(c, 'MOVE|5|31')
                captured, _ = act(c, 'MOVE|5|24')
                assert tile(captured, 24)[1:3] == '2c'
                assert captured['relations'][3] == 0
                act(c, 'DIPLO|3|2', 'neutral_defeated')
            act(player, 'END')
        if current_round == 4:
            assert state(a)['proposal'] != congress['proposal']
            for player in (a, b, c):
                act(player, 'VOTE|0')
            assert state(a)['lastVote'] == 0
    assert upgraded
    finished = state(a)
    assert finished['phase'] == 3 and finished['active'] == -1
    assert finished['winner'] == finished['rank'][0][0]
    assert all(x[1] >= y[1] for x, y in zip(finished['rank'], finished['rank'][1:]))
    assert finished['stats'][0] == [0, 1, 1, 3, 2, 1]
    assert state(b)['stats'] == state(c)['stats'] == finished['stats']
    for player in (a, b, c):
        assert request(player, f'LEAVE|{room}')['type'] == 'left'
        assert request(player, f'LEAVE|{room}') == {'type': 'left', 'room': room}
    assert request(spectator, f'JOIN|{room}')['code'] == 'no_room'
    assert request(spectator, 'LIST')['rooms'] == [[other_room, 0, 1, 1, 3]]
    request(a, f'JOIN|{other_room}')
    assert request(b, f'JOIN|{other_room}')['active'] == 0
    spectator.close()
    latest = None
    deadline = time.monotonic() + 14
    while time.monotonic() < deadline:
        latest = request(a, f'STATE|{other_room}')
        if latest['active'] == 1:
            break
        request(b, f'STATE|{other_room}')
        time.sleep(0.35)
    assert latest['active'] == 1 and latest['phase'] == 1
    assert latest['rank'][-1][0] == 0 and latest['rank'][-1][3] == 1
    request(b, f'LEAVE|{other_room}')
    alone = request(a, f'STATE|{other_room}')
    assert alone['phase'] == 3 and alone['winner'] == 1
    print('PASS: encrypted three-player match, room isolation, fog, combat, diplomacy, congress, results')
