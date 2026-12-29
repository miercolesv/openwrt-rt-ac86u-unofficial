'use strict';
'require view';
'require rpc';
'require ui';

function method(name) {
    return rpc.declare({ object: 'ac86u.boot', method: name, reject: true });
}
var status = method('status');
var actions = {
    prepareA: method('prepareA'), prepareB: method('prepareB'),
    keep: method('keep'),
    rebootA: method('rebootA'), rebootB: method('rebootB')
};

return view.extend({
    handleSave: null,
    handleSaveApply: null,
    handleReset: null,

    load: function() { return status(); },

    render: function(data) {
        var panel = E('div', { 'class': 'ac86u-boot', 'aria-live': 'polite' });
        var style = E('style', {}, [
            '.ac86u-boot{max-width:62rem}.ac86u-boot .slots{display:grid;grid-template-columns:repeat(auto-fit,minmax(15rem,1fr));gap:1rem;margin:1.2rem 0}' +
            '.ac86u-boot .slot{border:1px solid #8794a566;border-top:4px solid #8997aa;border-radius:6px;padding:1.2rem}' +
            '.ac86u-boot .active{border-top-color:#15966c}.ac86u-boot .pending{border-top-color:#d58b23}' +
            '.ac86u-boot .slot h3{margin:0 0 .45rem}.ac86u-boot .role{font-weight:600;margin-bottom:1.2rem}' +
            '.ac86u-boot .detail{opacity:.83;line-height:1.7}.ac86u-boot .foot{margin:1rem 0;display:flex;align-items:center;gap:1rem;flex-wrap:wrap}'
        ]);
        function replace(nodes) {
            while (panel.firstChild) panel.removeChild(panel.firstChild);
            nodes.forEach(function(n) { panel.appendChild(n); });
        }
        function stop(msg) {
            replace([E('p', { 'class': 'alert-message warning' }, [msg])]);
        }
        // what: "try" or "keep" the slot, or "reboot" into it. s is the status before it
        function confirmChange(what, target, s) {
            var reboot = what === 'reboot';
            var verb = { reboot: _('Reboot into slot '), keep: _('Keep slot ') }[what] ||
                (s.trial ? _('Go back to slot ') : _('Try slot '));
            var text = {
                reboot: _('The router will disconnect. The other installation has its own settings, login and SSH key. Reconnect on its LAN address.'),
                keep: _('This slot becomes the one that starts from now on.')
            }[what] || (s.trial ? _('The next start uses the slot from before. Reboot is a separate step.') :
                _('The next start uses this slot once. If it runs well for a minute, it stays. If it crashes, hangs or gets no network, the present slot comes back by itself. Reboot is a separate step.'));
            ui.showModal(verb + target + '?', [
                E('p', {}, [text]),
                E('p', {}, [_('Use Ethernet and stable power.')]),
                E('div', { 'class': 'right' }, [
                    E('button', { 'class': 'btn', 'data-modal-cancel': 'true', 'click': ui.hideModal }, [_('Cancel')]),
                    E('button', { 'class': 'btn cbi-button-action important', 'click': function(ev) {
                        ev.currentTarget.disabled = true;
                        ui.hideModal();
                        stop(_('Requesting change…'));
                        actions[what === 'keep' ? what : (reboot ? 'reboot' : 'prepare') + target]().then(function(r) {
                            if (!r || r.accepted !== true) throw new Error();
                            wait(0, reboot);
                        }).catch(function() {
                            stop(_('Request could not be confirmed. Refresh and check the slot status before trying again.'));
                        });
                    } }, [verb + target])
                ])
            ]);
        }
        function wait(attempt, reboot) {
            if (attempt > 45) return stop(_('Still waiting. Keep power connected. Check the router over SSH before continuing.'));
            setTimeout(function() {
                if (!panel.isConnected) return;
                status().then(function(r) {
                    if (r.state === 'busy') {
                        stop(_('Checking the boot areas and selector. Keep power connected…'));
                        wait(attempt + 1, reboot);
                    } else draw(r);
                }).catch(function() {
                    stop(reboot ? _('Connection lost. Wait for startup, then sign in again and verify the running slot.') :
                        _('Status unavailable. Keep power connected and check the router over SSH.'));
                });
            }, 1800);
        }
        function single(s) {
            var other = s.current === 'A' ? 'B' : 'A';
            var holds = {
                empty: _('Empty'),
                interrupted: _('The last choice was cut off'),
                damaged: _('Installation is not complete')
            }[s.holds] || _('Something else, for example the ASUS firmware');
            var nodes = ['A','B'].map(function(id) {
                var active = id === s.current;
                return E('section', { 'class': 'slot' + (active ? ' active' : '') }, [
                    E('h3', {}, [_('Slot ') + id]),
                    E('div', { 'class': 'role' }, [active ? _('Running') : holds])
                ]);
            });
            // The installation is there, only the piece with its number is missing. "dualboot next" puts it back
            if (s.holds === 'interrupted') return replace([
                E('p', {}, [_('The choice of the other slot was cut off, for example by a power failure. This slot keeps starting. To go on, run this over SSH:')]),
                E('div', { 'class': 'slots' }, nodes),
                E('pre', {}, ['dualboot next ' + other])
            ]);
            replace([
                E('p', {}, [_('There is one installation. A second one can go into the other half of the flash, with its own settings. Then you can switch between them here.')]),
                E('div', { 'class': 'slots' }, nodes),
                E('p', {}, [_('Copy an image of this port to /tmp on the router and run this over SSH. It only checks. The same line with --confirm at the end erases slot ') + other + _(' and writes the image there.')]),
                E('pre', {}, ['dualboot setup /tmp/IMAGE.bin']),
                E('p', { 'class': 'detail' }, [_('The running installation is not changed and stays the one that starts.')])
            ]);
        }
        function draw(s) {
            if (s.state === 'busy') {
                stop(_('A boot operation is in progress. Keep power connected…'));
                return wait(0, false);
            }
            if (s.state === 'rebooting')
                return stop(_('Restart requested. Sign in again after startup and check the running slot.'));
            if (s.state === 'onedisk')
                return stop(_('This router uses the one-disk layout, which takes the other half of the flash too. There is no room for a second installation.'));
            if (s.state === 'single' && /^[AB]$/.test(s.current))
                return single(s);
            if (s.state !== 'ready' || !/^[AB]$/.test(s.current) || !/^[AB]$/.test(s.preferred))
                return stop(_('Switching is locked. Check the layout, boot preference and system log over SSH. Do not retry or reboot after a failed write.'));
            var pending = s.current !== s.preferred;
            var target = s.current === 'A' ? 'B' : 'A';
            var cards = ['A','B'].map(function(id) {
                var active = id === s.current, next = id === s.preferred;
                var label = active ? (next ? _('Running · Default') : _('Running')) :
                    (next ? (s.once ? _('Tried at the next start') : _('Next start')) : _('Standby'));
                if (s.trial) label = active ? _('Running for a try') : _('Comes back if the try fails');
                return E('section', { 'class': 'slot' + (active ? ' active' : next ? ' pending' : '') }, [
                    E('h3', {}, [_('Slot ') + id]),
                    E('div', { 'class': 'role' }, [label]),
                    E('div', { 'class': 'detail' }, [
                        'OpenWrt', E('br'),
                        (s.numbers ? 'cferam.' + s.numbers[id] + ' · ' : '') + (id === 'A' ? '1 MiB' : '96 MiB') + _(' offset')
                    ])
                ]);
            });
            var footer = [E('span', {}, [_('Selector version ') + s.version])];
            if (L.hasViewPermission())
                (s.trial ? [['keep', s.current, _('Keep slot ')], ['try', target, _('Go back to slot ')]] :
                    pending ? [['reboot', target, _('Reboot into slot ')]] : [['try', target, _('Try slot ')]]
                ).reverse().forEach(function(b) {
                    footer.unshift(E('button', { 'class': 'btn cbi-button-action important',
                        'click': function() { confirmChange(b[0], b[1], s); }
                    }, [b[2] + b[1]]));
                });
            var intro = s.trial ? _('This slot runs for a try. It stays if it runs well for a minute, or when you keep it. After a crash or a restart before that, the other slot comes back.') :
                s.once ? (s.older ? _('The other slot is tried once. Its version cannot keep itself: it runs until the next restart, then this slot comes back.') :
                    _('The other slot is tried at the next start. If it does not run well, this slot comes back by itself.')) :
                pending ? _('The next start uses the other slot.') :
                _('Each installation has its own settings. Try the other slot, then restart. If it does not run well, this one comes back by itself.');
            replace((/^[AB]$/.test(s.returned) ? [
                E('p', { 'class': 'alert-message warning' }, [_('The try failed, this is the slot from before. Tried: slot ') + s.returned])
            ] : []).concat([
                E('p', {}, [intro]),
                E('div', { 'class': 'slots' }, cards),
                E('div', { 'class': 'foot' }, footer),
                E('p', { 'class': 'detail' }, [_('RT-AC86U dual boot. Never enable One Disk while using both slots.')])
            ]));
        }
        draw(data);
        return E('div', {}, [style, E('h2', {}, [_('Dual Boot')]), panel]);
    }
});
