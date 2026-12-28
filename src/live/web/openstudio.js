// Between ReaSet's page and OpenStudio. The page only shows: what plays next is decided in the program, so that a phone
// that loses the network changes nothing. ES5, like the page, for old tablets.
(function () {
    var token = '', list = null, state = null, stateAt = 0, pending = null;
    try { token = localStorage.getItem('openstudio_token') || ''; } catch (e) {}

    var css = document.createElement('style');  // what has no counterpart here
    css.textContent = '#tab-btn-lyrics,#tab-btn-chords,#stab-btn-lyrics,#stab-btn-chords,#ap-tab-lyrics,#ap-tab-chords,#cw-lyrics,#cw-chords,' +
        '#setlistSelect,.app-setlist-row .n-btn-new[onclick^="createSetlist"],#dotMenuWrap,.t-btn-sync,.os-hidden{display:none!important}' +
        '#os-list-name{flex:1;min-width:0;overflow:hidden;text-overflow:ellipsis;white-space:nowrap;font-weight:600}';
    document.head.appendChild(css);
    var name = document.createElement('span');
    name.id = 'os-list-name';
    var select = document.getElementById('setlistSelect');
    select.parentNode.insertBefore(name, select);
    ['smoothSeekToggle', 'initSongMidiToggle'].forEach(function (id) { var e = document.getElementById(id); if (e) e.closest('.toggle-row').className += ' os-hidden'; });
    ['wwr_start()', '_syncPushNow()'].forEach(function (f) { var e = document.querySelector('#sidebar .sidebar-action-btn[onclick^="' + f + '"]'); if (e) e.closest('.sidebar-section').className += ' os-hidden'; });

    // ---- what the page does by itself with REAPER, and does not here
    _suppressAutoTransport = function () { return true; };
    _syncStartPlayerPolling = _dcStartHeartbeat = _dcStopHeartbeat = _syncPushSoon = _syncPushNow = _syncPullNow = triggerMidi = function () {};
    _setPanelStatus = function () {};
    _computeProjectFingerprint = function () { return 'openstudio'; };  // colours and descriptions go by the id of the song

    // ---- what is pressed
    function post(path, body, done) {
        var r = new XMLHttpRequest();
        r.open('POST', path);
        r.setRequestHeader('Content-Type', 'application/json');
        r.setRequestHeader('X-OpenStudio', token || '-');
        r.onload = function () { done(r.status, r.responseText); };
        r.onerror = function () { done(0, ''); };
        r.send(JSON.stringify(body));
    }
    function send(c) {
        if (REASET_MODE !== 'director') return;
        post('command', c, function (status) { if (status === 403) { become('player'); chooseMode('director'); } });
    }
    function become(mode) {
        REASET_MODE = mode;
        try { localStorage.setItem('reaset_mode', mode); } catch (e) {}
        document.getElementById('mode-select-overlay').classList.remove('open', 'forced');
        applyModeUI();
    }
    function login(pin) {
        post('login', { pin: pin }, function (status, text) {
            if (status === 200) {
                token = JSON.parse(text).token;
                try { localStorage.setItem('openstudio_token', token); } catch (e) {}
                become('director');
            } else if (status === 429) window.alert(t('Too many wrong PINs. Wait a moment.'));
            else if (status === 403) {
                if (pin) window.alert(t('Wrong PIN.'));
                var typed = window.prompt(t('Director PIN:'));
                if (typed) login(typed.trim());
            }
        });
    }
    I18N_MAP['Director PIN:'] = ['Director PIN:', 'PIN de Director:'];
    I18N_MAP['Wrong PIN.'] = ['Wrong PIN.', 'PIN incorrecto.'];
    I18N_MAP['Too many wrong PINs. Wait a moment.'] = ['Too many wrong PINs. Wait a moment.', 'Demasiados PIN incorrectos. Espera un momento.'];
    chooseMode = function (mode) { if (mode === 'director') login(''); else become(mode); };

    function song(id) { for (var i = 0; i < displayList.length; i++) if (displayList[i].id == id) return displayList[i]; return null; }
    playRegion = function (start, id) { send({ op: 'go', id: id }); };
    cueRegion = function (start, id) { flashRow(id); send({ op: 'cue', id: id }); };
    smartStop = function () { send({ op: 'stop' }); };
    togglePlay = function () { send({ op: 'toggle' }); };
    toggleCurrentLoop = function (e) { if (e) e.stopPropagation(); send({ op: 'loop' }); };
    toggleLoop = function (id) { var s = song(id); if (s) send({ op: 'set', id: id, loop: !s.loop }); };
    toggleSkip = function (id) { var s = song(id); if (s) send({ op: 'set', id: id, skip: !s.skipped }); };
    toggleSubLoop = function (id) { var s = window.subStates[id]; if (s) send({ op: 'set', id: id, loop: !s.loop }); };
    toggleSubSkip = function (id) { var s = window.subStates[id]; if (s) send({ op: 'set', id: id, skip: !s.skipped }); };
    setSongEnd = function (id, how, seconds) { send({ op: 'set', id: id, atEnd: how === 'continue' ? 'next' : how, wait: Math.max(1, parseInt(seconds, 10) || 5) }); };
    toggleChain = function (id) { cycleSongEnd(id); };
    ['queueModeToggle:queue', 'autoStopToggle:autoStop'].forEach(function (x) {
        var e = document.getElementById(x.split(':')[0]);
        e.onchange = function () { send({ op: 'option', key: x.split(':')[1], value: e.checked }); };
    });
    // The page saves after each change of order, by hand or by number
    saveCurrentState = function () {
        setTimeout(function () {
            if (!list || isDragging) return;
            var now = displayList.map(function (s) { return s.id; }), was = list.songs.map(function (s) { return s.id; });
            if (now.length === was.length && now.join() !== was.join()) send({ op: 'order', ids: now });
        }, 0);
    };

    // ---- what comes from the program
    function show(l) {
        list = l;
        name.textContent = l.name;
        currentSetlistName = l.name;
        setlists = {}; setlists[l.name] = [];
        document.getElementById('queueModeToggle').checked = l.queue;
        document.getElementById('autoStopToggle').checked = l.autoStop;
        var regions = ['REGION_LIST'], old = {};
        displayList.forEach(function (s) { old[s.id] = s; });
        g_projectKey = 'openstudio';
        displayList = l.songs.map(function (s) {
            var o = g_songOverrides[s.id] = g_songOverrides[s.id] || {};
            o.stopAfter = s.atEnd === 'stop';
            o.delayAfter = s.atEnd === 'wait' ? s.wait : 0;
            regions.push(['REGION', s.name, s.id, s.start, s.end, s.color].join('\t'));
            s.sections.forEach(function (x) {
                window.subStates[x.id] = { loop: x.loop, skipped: x.skip, loopFull: false, loopMax: null, loopCount: 0, _loopDefault: false, _skipInit: true };
                regions.push(['REGION', x.name, x.id, x.start, x.end, x.color].join('\t'));
            });
            var d = old[s.id] || { id: s.id };
            d.chain = s.atEnd === 'next'; d.skipped = s.skip; d.loop = s.loop; d.displayName = s.name;
            d.name = s.name; d.start = s.start; d.end = s.end; d.duration = s.end - s.start;
            return d;
        });
        initialized = true;
        lastRenderChecksum = '';
        regions.push('REGION_LIST_END');
        wwr_onreply(regions.join('\n'));
        queued();
    }
    function queued() {
        var id = state ? state.queued : '', all = document.querySelectorAll('.queued');
        for (var i = 0; i < all.length; i++) if (all[i].id !== 'row-' + id && all[i].id !== 'subrow-' + id) all[i].classList.remove('queued');
        queuedRegion = id ? song(id) || _findSubById(id) : null;
        var row = id && (document.getElementById('subrow-' + id) || document.getElementById('row-' + id));
        if (row) row.classList.add('queued');
    }
    function draw() {
        if (pending && !isDragging) { var l = pending; pending = null; show(l); }
        var age = (Date.now() - stateAt) / 1000;
        if (!state || age > 2.5) { if (stateAt) _setConnBanner(true); return; }  // nothing is made up while the network is gone
        _setConnBanner(false);
        wwr_onreply('TRANSPORT\t' + (state.playing ? 1 : 0) + '\t' + (state.seconds + (state.playing ? Math.min(age, .3) : 0)));
        queued();
    }
    function listen() {
        var from = new EventSource('events');
        from.onmessage = function (e) {
            var m = JSON.parse(e.data);
            if (m.songs) pending = m; else { state = m; stateAt = Date.now(); }
        };
        from.onerror = function () { if (from.readyState === 2) { from.close(); setTimeout(listen, 1000); } };
    }
    setInterval(draw, 40);
    listen();
})();
