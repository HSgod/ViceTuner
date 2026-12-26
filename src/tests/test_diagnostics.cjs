// Run with node --test src/tests/test_diagnostics.cjs. No network or browser required.
const {test} = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');
const html = fs.readFileSync(path.join(__dirname, '../../ui/index.html'), 'utf8');
const script = new vm.Script(html.split('<script>')[1].split('</script>')[0]);
const tick = () => new Promise(resolve => setImmediate(resolve));
const reply = data => ({ok:true, json:async () => data});
const waiting = {game_attached:0, config:{}, sliders:{}};
const inactive = {...waiting, attach_error:'xom_no_match'};

async function page() {
    const nodes = {};
    const document = {
        addEventListener(){}, querySelectorAll(){return [];},
        getElementById(id) {
            assert.ok(html.includes('id="' + id + '"'), id);
            return nodes[id] ??= {
                style:{}, classList:{toggle(){},add(){},remove(){}},
                set textContent(value) {this.innerHTML = value;},
                get textContent() {return this.innerHTML;}
            };
        }
    };
    const api = {status:() => reply(waiting), diag:() => reply({attached:0})};
    const ui = vm.createContext({
        document, setInterval(){}, setTimeout(){}, clearTimeout(){},
        async fetch(url) {
            if (url === '/api/status') return api.status();
            assert.equal(url, '/api/diagnostics?dry_run=1');
            return api.diag();
        }
    });
    script.runInContext(ui);
    // Keep real routing, fetch handlers and DOM updates, skip unrelated controls.
    ui.renderAllCfg = ui.renderVis = ui.renderSliders = ui.renderCam = () => {};
    await tick();
    ui.setTab(3);
    await tick();
    assert.match(nodes.diagGrid.innerHTML, /Waiting/);
    return {ui, nodes, api, poll:async () => {await ui.loadStatus(false); await tick();}};
}

test('lost response cannot leave an inactive session waiting', async () => {
    const {api, nodes, poll} = await page();
    api.status = () => reply(inactive);
    api.diag = () => {throw Error('offline');};
    await poll();
    assert.match(nodes.diagGrid.innerHTML, /No matching XOM/);
    assert.match(nodes.attachBar.textContent, /No matching XOM/);
    assert.doesNotMatch(nodes.diagGrid.innerHTML, /Waiting/);
});

test('manual failure is reported and retried once the next poll succeeds', async () => {
    const {api, nodes, poll} = await page();
    api.diag = () => ({...reply({attached:0}), ok:false});
    await nodes.btnRefDiag.onclick();
    assert.match(nodes.toast.textContent, /failed/i);
    assert.match(nodes.diagGrid.textContent, /Retrying/);
    let calls = 0;
    api.diag = () => { calls++; return reply({attached:0}); };
    await poll();
    await poll();
    assert.equal(calls, 1);
    assert.match(nodes.diagGrid.innerHTML, /Waiting/);
    await nodes.btnRefDiag.onclick();
    assert.equal(nodes.toast.textContent, 'Diagnostics refreshed');
});

test('a late diagnostic response cannot overwrite a new session', async () => {
    const {api, nodes, poll} = await page();
    let finish;
    api.diag = () => new Promise(resolve => {finish = resolve;});
    const old = nodes.btnRefDiag.onclick();
    api.status = () => reply(inactive);
    api.diag = () => reply({attached:0, attach_error:inactive.attach_error});
    await poll();
    finish(reply({attached:0}));
    await old;
    assert.match(nodes.diagGrid.innerHTML, /No matching XOM/);
    assert.equal(nodes.toast?.textContent, undefined);
});

test('a poll started before a full refresh cannot consume it', async () => {
    const {ui, api} = await page();
    let finish, finishFull;
    api.status = () => new Promise(resolve => {finish = resolve;});
    const poll = ui.loadStatus(false);
    api.status = () => new Promise(resolve => {finishFull = resolve;});
    const full = ui.loadStatus(true);
    finish(reply({...waiting, preset:1}));
    await poll;
    finishFull(reply({...waiting, preset:4}));
    await full;
    assert.equal(vm.runInContext('state.preset', ui), 4);
});

test('stale failure and mismatched JSON cannot replace a live session', async () => {
    const {api, nodes, poll} = await page();
    let fail;
    api.diag = () => new Promise((_, reject) => {fail = reject;});
    const old = nodes.btnRefDiag.onclick();
    api.status = () => reply({...waiting, game_attached:1, pid:42, xom_mode:1});
    api.diag = () => reply({attached:1, xom_mode:1, dry_ok:1});
    await poll();
    fail(Error('offline'));
    await old;
    assert.equal(nodes.toast?.textContent, undefined);
    assert.match(nodes.diagGrid.innerHTML, /Data-Only OK/);
    api.diag = () => reply({attached:0, attach_error:'xom_no_match'});
    await nodes.btnRefDiag.onclick();
    assert.match(nodes.toast.textContent, /failed/i);
    assert.doesNotMatch(nodes.diagGrid.innerHTML, /No matching XOM/);
    api.diag = () => reply({attached:1, xom_mode:1, dry_ok:1});
    await poll();
    assert.match(nodes.diagGrid.innerHTML, /Data-Only OK/);
});

test('a failed automatic refresh recovers only while System is open', async () => {
    const {ui, api, nodes, poll} = await page();
    api.status = () => reply({...waiting, game_attached:1, pid:1});
    let calls = 0;
    api.diag = () => {
        if (++calls === 1) throw Error('timeout');
        return reply({attached:1, dry_ok:1});
    };
    await poll();
    assert.match(nodes.diagGrid.textContent, /Retrying/);
    ui.setTab(0);
    await poll();
    assert.equal(calls, 1);
    ui.setTab(3);
    await tick();
    await poll();
    assert.equal(calls, 2);
    assert.match(nodes.diagGrid.innerHTML, /Pass/);
});

test('a late status cannot roll back a newer poll or lose a full refresh', async () => {
    const {ui, api, nodes, poll} = await page();
    let finish;
    api.status = () => new Promise(resolve => {finish = resolve;});
    const old = ui.loadStatus(true);
    api.status = () => reply({...inactive, preset:3});
    await poll();
    finish(reply({...waiting, preset:1}));
    await old;
    assert.match(nodes.attachBar.textContent, /No matching XOM/);
    assert.equal(vm.runInContext('state.preset', ui), 3);
});
