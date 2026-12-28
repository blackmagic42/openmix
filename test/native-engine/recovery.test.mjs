// Automatic recovery of the C++ engine after a confirmed utility process exit.
// No audio device, Electron process or real plugin is used by these tests.
import test from 'node:test';
import assert from 'node:assert/strict';
import { NativeEngine } from '../../src/js/native-engine.js';
import { makeEngine, makeOmEngine, makeWindow, FakeClock, FakeAudioBuffer, drive } from './helpers.mjs';

const buffer = (seconds = 4) => new FakeAudioBuffer({ length: seconds * 48000, sampleRate: 48000 });

async function recoverySession() {
  const clock = new FakeClock();
  const win = makeWindow();
  const hosts = [];
  let running = false;
  let subscriptions = 0;
  const om = makeOmEngine(clock, win, {
    onHost(host) {
      hosts.push(host);
      running = true;
      if (hosts.length > 1) {
        // A new native process can have an entirely different clock origin.
        const origin = clock.now();
        host.engineNow = () => (clock.now() - origin) / 1000 + 2;
      }
    }
  });
  const info = om.info;
  om.info = async () => ({ ...(await info()), running });
  const onExit = om.onExit;
  om.onExit = (cb) => { subscriptions++; onExit(cb); };
  const t = await makeEngine(NativeEngine, {
    clock, win, om,
    storage: { audioOutput: 'master' },
    devices: [
      { kind: 'audiooutput', deviceId: 'master', label: 'Main output' },
      { kind: 'audiooutput', deviceId: 'phones', label: 'DJ headphones' }
    ]
  });
  assert.equal(t.engine.status, 'native');
  const exit = (code = 1) => {
    running = false;
    om.host.silent = true;
    om.exitCb({ code });
  };
  return { ...t, hosts, exit, subscriptions: () => subscriptions };
}

test('confirmed C++ exit reconnects once with fresh ports and restores the mix on the new clock', async () => {
  const t = await recoverySession();
  const { engine, clock, hosts, om } = t;
  const [a, b] = engine.decks;
  const original = buffer(8);
  a.loadTrack({ buffer: original, bpm: 125, hotCues: [1, null, 3] });
  b.loadTrack({ buffer: buffer(), bpm: 120 });
  a.setTempo(1.05);
  a.setKeylock(true);
  a.setKey(2);
  a.setLoop(1, 5);
  a.seek(2);
  a.play();
  b.seek(0.75);
  b.setVolume(0.36);
  b.setEq('low', -1);
  engine.setMasterVolume(0.72);
  engine.setCrossfader(0.24);
  assert.equal(await drive(clock, engine.setPhonesDevice('phones')), true);
  await clock.advance(100);
  const before = a.currentTime();
  const oldLink = engine._link;
  const oldContext = engine.ctx;
  t.exit();
  om.exitCb({ code: 1 });
  await clock.advance(1500);
  assert.equal(hosts.length, 2, 'one replacement for duplicate exit notifications');
  assert.equal(t.subscriptions(), 1, 'one exit subscription for the lifetime of the facade');
  assert.equal(oldLink.closed, true);
  assert.notEqual(engine._link, oldLink);
  assert.equal(engine.status, 'native');
  assert.equal(engine.ctx, oldContext);
  assert.equal(engine.decks[0], a);
  assert.equal(a.buffer, original);
  assert.deepEqual(a.hotCues.slice(0, 3), [1, null, 3]);
  const next = hosts[1];
  assert.equal(next.cmds('hello').length, 1);
  assert.equal(next.cmds('hello')[0].reset, true);
  assert.equal(next.cmds('device.open').length, 1);
  assert.equal(next.cmds('device.phones').length, 1);
  assert.deepEqual(next.cmds('deck.load').map(c => c.deck).sort(), [0, 1]);
  assert.deepEqual(next.cmds('deck.play').map(c => c.deck), [0], 'paused deck stays paused');
  const seek = next.cmds('deck.seek').find(c => c.deck === 0);
  assert.ok(seek && Math.abs(seek.t - before) < 0.001, 'resume from the frozen position without adding downtime');
  assert.equal(next.cmds('deck.seek').find(c => c.deck === 1).t, 0.75);
  assert.ok(next.cmds('deck.tempo').some(c => c.deck === 0 && c.r === 1.05));
  assert.ok(next.cmds('deck.loop').some(c => c.deck === 0 && c.start === 1 && c.end === 5));
  assert.ok(next.cmds('deck.keylock').some(c => c.deck === 0 && c.on));
  assert.ok(next.cmds('deck.key').some(c => c.deck === 0 && c.semi === 2));
  assert.ok(next.cmds('deck.volume').some(c => c.deck === 1 && c.v === 0.36));
  assert.ok(next.cmds('deck.eq').some(c => c.deck === 1 && c.band === 'low' && c.v === -1));
  assert.equal(next.cmds('master.volume').at(-1).v, 0.72);
  assert.equal(next.cmds('xf.set').at(-1).x, 0.24);
  assert.ok(Math.abs(engine.engineNow() - next.engineNow()) < 0.005, 'new clock synchronized');
  const resumed = a.currentTime();
  await clock.advance(100);
  assert.ok(Math.abs(a.currentTime() - resumed - 0.105) < 0.005, 'transport advances at the restored tempo');
  assert.equal(engine.fallbackReason, null);
  assert.equal(om.calls.includes('kill'), false);
  assert.deepEqual(t.webLog, []);
  engine._closeLink('test complete');
});

test('a pause during recovery takes precedence over the pre-crash playing state', async () => {
  const t = await recoverySession();
  const d = t.engine.decks[0];
  d.loadTrack({ buffer: buffer(), bpm: 120 });
  d.seek(1);
  d.play();
  await t.clock.advance(30);
  t.om.connectDelay = 300;
  t.exit();
  await t.clock.advance(50);
  d.pause();
  d.seek(1.5);
  await t.clock.advance(1500);
  assert.equal(t.engine.status, 'native');
  assert.equal(t.hosts.length, 2);
  assert.equal(t.hosts[1].cmds('deck.play').length, 0);
  assert.equal(t.hosts[1].cmds('deck.seek').at(-1).t, 1.5);
  assert.equal(d.playing, false);
  assert.deepEqual(t.webLog, []);
  t.engine._closeLink('test complete');
});

test('a stalled but still running host never triggers a parallel audio engine', async () => {
  const t = await recoverySession();
  t.host.emit({ ev: 'device', reason: 'stalled' });
  await t.clock.advance(3000);
  assert.equal(t.hosts.length, 1);
  assert.equal(t.om.calls.includes('kill'), false);
  assert.equal(t.engine.status, 'failed');
  assert.deepEqual(t.webLog, []);
  t.exit();
  await t.clock.advance(1500);
  assert.equal(t.hosts.length, 2, 'recovery becomes safe after the confirmed exit');
  assert.equal(t.engine.status, 'native');
  t.engine._closeLink('test complete');
});

test('recovery does not restart recording and keeps the interrupted recording path', async () => {
  const t = await recoverySession();
  const rec = await drive(t.clock, t.engine.startRecording());
  assert.equal(rec.ok, true);
  t.exit();
  await t.clock.advance(1500);
  assert.equal(t.engine.status, 'native');
  assert.equal(t.engine.recording, false);
  assert.equal(t.hosts[1].cmds('rec.start').length, 0);
  const interrupted = t.events.filter(e => e.type === 'rec.status' && !e.active && e.path === rec.path);
  assert.equal(interrupted.length, 1);
  assert.equal(t.engine._interruptedRecordingPath, rec.path);
  assert.deepEqual(t.webLog, []);
  t.engine._closeLink('test complete');
});

test('stem recovery timeout retains PCM and rejects a stale acknowledgement after retry', async () => {
  const t = await recoverySession();
  const d = t.engine.decks[0];
  const stems = () => ({ vocals: buffer(1), drums: buffer(1), bass: buffer(1) });
  d.loadTrack({ buffer: buffer(1), bpm: 120 });
  d.loadStems(stems());
  d.toggleStem('vocals');
  d.play();
  await t.clock.advance(200);
  t.exit();
  await t.clock.advance(1500);
  const next = t.hosts[1];
  const pcm = stems();
  d.loadStems({ ...pcm });
  await t.clock.advance(200);
  const expired = next.cmds('deck.stemGain').at(-1).seq;
  assert.ok(Number.isSafeInteger(expired));
  await t.clock.advance(3001);
  assert.equal(d._stemStreams, null);
  assert.equal(d._stemRecoveryPending, true);
  assert.equal(d.stemsOn, false);
  assert.equal(d.stemGains.vocals.gain.value, 0);
  for (const [name, source] of Object.entries(pcm)) assert.strictEqual(d.stems[name], source);
  d.play();
  assert.equal(d.playing, false);
  d.loadStems(d.stems);
  await t.clock.advance(200);
  const fresh = next.cmds('deck.stemGain').at(-1).seq;
  assert.ok(fresh > expired);
  next.state({ ack: expired });
  await t.clock.advance(10);
  d.play();
  await t.clock.advance(10);
  assert.equal(d._stemRecoveryPending, true);
  assert.equal(d.playing, false);
  assert.equal(next.cmds('deck.play').length, 0);
  assert.equal(t.events.filter(e => e.type === 'stems-restored').length, 0);
  next.state({ ack: fresh });
  await t.clock.advance(10);
  assert.equal(d._stemRecoveryPending, false);
  assert.equal(d.stemsOn, true);
  assert.equal(d.stemGains.vocals.gain.value, 0);
  assert.deepEqual(next.decks[0].stemGains, [0, 1, 1, 1]);
  assert.equal(d.playing, false);
  assert.equal(d._stemStreams, null);
  assert.equal(typeof d.stems.vocals.copyFromChannel, 'undefined');
  assert.equal(t.events.filter(e => e.type === 'stems-restored').length, 1);
  d.play();
  await t.clock.advance(30);
  assert.equal(next.cmds('deck.play').length, 1);
  assert.deepEqual(t.webLog, []);
  t.engine._closeLink('test complete');
});

test('changing track cancels pending stem confirmation and its timeout', async () => {
  const t = await recoverySession();
  const d = t.engine.decks[0];
  const stems = () => ({ vocals: buffer(1), drums: buffer(1), bass: buffer(1) });
  d.loadTrack({ buffer: buffer(1), bpm: 120 });
  d.loadStems(stems());
  d.toggleStem('vocals');
  await t.clock.advance(200);
  t.exit();
  await t.clock.advance(1500);
  const next = t.hosts[1];
  d.loadStems(stems());
  await t.clock.advance(200);
  assert.ok(d._stemStreams?.recovery);
  const oldDeck = { ...next.decks[0] };
  const oldAck = next.cmds('deck.stemGain').at(-1).seq;
  const before = t.events.length;
  const replacement = buffer(4);
  d.loadTrack({ buffer: replacement, bpm: 128 });
  await t.clock.advance(100);
  assert.notEqual(d._loadId, oldDeck.loadId);
  next.state({ ack: oldAck, decks: [oldDeck] });
  await t.clock.advance(3100);
  assert.strictEqual(d.buffer, replacement);
  assert.equal(d._stemRecoveryPending, false);
  assert.equal(d._stemStreams, null);
  assert.equal(d.stems, null);
  assert.equal(d.stemsOn, false);
  assert.equal(t.events.slice(before).some(e => e.type === 'stems-restored' || e.type === 'stems-unavailable'), false);
  d.play();
  await t.clock.advance(30);
  assert.equal(d.playing, true);
  assert.equal(next.cmds('deck.play').length, 1);
  assert.deepEqual(t.webLog, []);
  t.engine._closeLink('test complete');
});

test('released stems with muted vocals cannot resume as an unfiltered full mix', async () => {
  const t = await recoverySession();
  const d = t.engine.decks[0];
  d.loadTrack({ buffer: buffer(1), bpm: 120 });
  d.loadStems({ vocals: buffer(1), drums: buffer(1), bass: buffer(1) });
  d.toggleStem('vocals');
  d.play();
  await t.clock.advance(200);
  assert.equal(d.stemGains.vocals.gain.value, 0);
  assert.equal(d._stemStreams, null);
  assert.equal(typeof d.stems.vocals.copyFromChannel, 'undefined');
  t.exit();
  await t.clock.advance(1500);
  assert.equal(t.engine.status, 'native');
  assert.equal(d.stemGains.vocals.gain.value, 0);
  const next = t.hosts[1];
  assert.equal(next.cmds('deck.play').filter(c => c.deck === 0).length, 0, 'no stem source available, keep this deck paused');
  assert.equal(d.playing, false);
  assert.ok(t.events.some(e => e.type === 'stems-unavailable' && e.deck === 0));

  // A new PLAY request must not expose muted vocals while the recovered
  // engine only has the original track. This also covers controller input.
  d.play();
  await t.clock.advance(50);
  assert.equal(d.playing, false, 'PLAY must wait for the missing stems');
  assert.equal(next.cmds('deck.play').filter(c => c.deck === 0).length, 0);
  assert.equal(d.stemGains.vocals.gain.value, 0);

  // Rebuilding the same track must preserve its mix until every stem has
  // been acknowledged. A fresh manual PLAY is required after recovery.
  d.loadStems({ vocals: buffer(1), drums: buffer(1), bass: buffer(1) });
  assert.equal(d.stemGains.vocals.gain.value, 0, 'rebuilding stems must retain muted vocals');
  d.play();
  assert.equal(d.playing, false, 'no playback during the stem transfer');
  await t.clock.advance(300);
  // PCM completion alone cannot prove that the audio thread applied the mute.
  const activation = next.cmds('deck.stemsOn').filter(c => c.deck === 0 && c.on).at(-1);
  assert.ok(activation, 'the replacement engine must activate the rebuilt stems');
  const gains = next.cmds('deck.stemGain').filter(c => c.deck === 0 && c.seq > activation.seq);
  assert.equal(gains.length, 4);
  assert.ok(gains.every(c => c.tau === 0), 'restore gains without an audible ramp');
  const ack = gains.at(-1).seq;
  assert.ok(Number.isSafeInteger(ack));
  assert.equal(next.decks[0].stemsReady, true);
  assert.equal(next.decks[0].stemsOn, true);
  assert.deepEqual(next.decks[0].stemGains, [0, 1, 1, 1]);

  const assertLocked = async (reason) => {
    d.play();
    d.scrubStart();
    d.scrubMove(0.25);
    d.spinSound('backspin');
    await t.clock.advance(5);
    assert.equal(d.playing, false, reason);
    assert.equal(d.stemGains.vocals.gain.value, 0, reason);
    assert.equal(next.cmds('deck.play').length, 0, reason);
    assert.equal(next.cmds('deck.scratch').length, 0, reason);
    assert.equal(next.cmds('deck.spin').length, 0, reason);
    assert.equal(t.events.some(e => e.type === 'stems-restored'), false, reason);
  };
  await assertLocked('queued gains are not confirmed gains');
  next.state({ ack: ack - 1 });
  await assertLocked('the last gain has not been applied');
  next.state({ ack, epoch: next.epoch + 1 });
  await assertLocked('snapshot from another engine epoch');
  for (const [reason, patch] of [
    ['snapshot from another track', { loadId: next.decks[0].loadId + 1 }],
    ['stems still unavailable', { stemsReady: false }],
    ['original mix still selected', { stemsOn: false }],
    ['vocals unexpectedly enabled', { stemGains: [1, 1, 1, 1] }],
    ['incomplete gain snapshot', { stemGains: [0] }],
    ['another stem unexpectedly muted', { stemGains: [0, 0, 1, 1] }]
  ]) {
    next.state({ ack, decks: next.decks.map((x, i) => i === 0 ? { ...x, ...patch } : x) });
    await assertLocked(reason);
  }
  next.state({ ack });
  await t.clock.advance(10);
  assert.equal(d._stemStreams, null, 'all rebuilt stems acknowledged');
  assert.equal(d._stemRecoveryPending, false, 'the audio thread confirmed the complete mix');
  assert.equal(t.events.filter(e => e.type === 'stems-restored' && e.deck === 0).length, 1);
  next.state({ ack });
  await t.clock.advance(5);
  assert.equal(t.events.filter(e => e.type === 'stems-restored' && e.deck === 0).length, 1, 'no duplicate restoration');
  assert.equal(d.playing, false, 'rebuilding stems must not trigger autoplay');
  assert.equal(next.cmds('deck.play').filter(c => c.deck === 0).length, 0);
  assert.ok(next.cmds('deck.stemGain').some(c => c.deck === 0 && c.stem === 'vocals' && c.v === 0),
    'the replacement engine must receive the saved vocal mute');
  d.play();
  await t.clock.advance(50);
  assert.equal(d.playing, true, 'manual playback available after confirmed restoration');
  assert.equal(next.cmds('deck.play').filter(c => c.deck === 0).length, 1);
  assert.equal(d.stemGains.vocals.gain.value, 0);
  assert.deepEqual(t.webLog, []);
  t.engine._closeLink('test complete');
});
