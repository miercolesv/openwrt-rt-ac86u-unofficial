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
        var panel = E('div', { 'aria-live': 'polite' });
        function replace(nodes) {
            while (panel.firstChild) panel.removeChild(panel.firstChild);
            nodes.forEach(function(n) { panel.appendChild(n); });
        }
        function stop(msg) {
            replace([E('p', { 'class': 'alert-message warning' }, [msg])]);
        }
        function busy(msg) {
            replace([E('p', { 'class': 'spinning' }, [msg])]);
        }
        // The tables of LuCI itself: no style of our own, so every theme and the phone view fit
        function section(title, descr, nodes) {
            return E('div', { 'class': 'cbi-section' }, [E('h3', {}, [title])].concat(
                descr ? [E('div', { 'class': 'cbi-section-descr' }, [descr])] : [], nodes));
        }
        function slots(titles, rows) {
            return E('table', { 'class': 'table cbi-section-table' }, [
                E('tr', { 'class': 'tr table-titles' }, titles.map(function(t) { return E('th', { 'class': 'th' }, [t]); }))
            ].concat(rows.map(function(row, n) {
                return E('tr', { 'class': 'tr cbi-section-table-row cbi-rowstyle-' + (n + 1), 'data-state': row.state },
                    row.map(function(cell, i) {
                        return Array.isArray(cell) ? E('td', { 'class': 'td cbi-section-actions' }, [E('div', {}, cell)]) :
                            E('td', { 'class': 'td', 'data-title': titles[i] }, [cell]);
                    }));
            })));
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
                        busy(_('Requesting change…'));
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
                        busy(_('Checking the boot areas and selector. Keep power connected…'));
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
            var table = slots([_('Slot'), _('Status')], ['A','B'].map(function(id) {
                var row = [_('Slot ') + id, id === s.current ? _('Running') : holds];
                row.state = id === s.current ? 'active' : 'other';
                return row;
            }));
            // The installation is there, only the piece with its number is missing. "dualboot next" puts it back
            if (s.holds === 'interrupted') return replace([
                section(_('Installations'), _('The choice of the other slot was cut off, for example by a power failure. This slot keeps starting.'), [table]),
                section(_('Go on'), _('Run this over SSH:'), [E('pre', {}, ['dualboot next ' + other])])
            ]);
            replace([
                section(_('Installations'), _('There is one installation. A second one can go into the other half of the flash. Then you can switch between them here.'), [table]),
                section(_('Second installation'), _('Copy an image of this port to /tmp on the router and run this over SSH. It only checks. The same line with --confirm at the end erases slot ') + other +
                    _(' and writes the image there. The running installation is not changed and stays the one that starts.'),
                    [E('pre', {}, ['dualboot setup /tmp/IMAGE.bin'])])
            ]);
        }
        function draw(s) {
            if (s.state === 'busy') {
                busy(_('A boot operation is in progress. Keep power connected…'));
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
            var can = L.hasViewPermission();
            function button(what, id, verb, style) {
                return E('button', { 'class': 'btn cbi-button cbi-button-' + style,
                    'click': function() { confirmChange(what, id, s); } }, [verb + id]);
            }
            var rows = ['A','B'].map(function(id) {
                var active = id === s.current, next = id === s.preferred;
                var label = active ? (next ? _('Running · Default') : _('Running')) :
                    (next ? (s.once ? _('Tried at the next start') : _('Next start')) : _('Standby'));
                if (s.trial) label = active ? _('Running for a try') : _('Comes back if the try fails');
                var row = [_('Slot ') + id, label,
                    s.kernels[id] === 'unknown' ? _('Unknown') : 'Linux ' + s.kernels[id],
                    s.numbers ? 'cferam.' + s.numbers[id] : '-', id === 'A' ? '1 MiB' : '96 MiB'];
                if (can) row.push(
                    active ? (s.trial ? [button('keep', id, _('Keep slot '), 'action important')] : []) :
                    s.trial ? [button('try', id, _('Go back to slot '), 'neutral')] :
                    pending ? [button('reboot', id, _('Reboot into slot '), 'action important')] :
                    [button('try', id, _('Try slot '), 'action important')]);
                row.state = active ? 'active' : next ? 'pending' : 'standby';
                return row;
            });
            var intro = s.trial ? _('This slot runs for a try. It stays if it runs well for a minute, or when you keep it. After a crash or a restart before that, the other slot comes back.') :
                s.once ? (s.older ? _('The other slot is tried once. Its version cannot keep itself: it runs until the next restart, then this slot comes back.') :
                    _('The other slot is tried at the next start. If it does not run well, this slot comes back by itself.')) :
                pending ? _('The next start uses the other slot.') :
                _('Try the other slot, then restart. If it does not run well, this one comes back by itself.');
            replace((/^[AB]$/.test(s.returned) ? [
                E('p', { 'class': 'alert-message warning' }, [_('The try failed, this is the slot from before. Tried: slot ') + s.returned])
            ] : []).concat([
                section(_('Installations'), intro, [
                    slots([_('Slot'), _('Status'), _('Kernel'), _('Boot file'), _('Offset')].concat(can ? [''] : []), rows)
                ]),
                E('div', { 'class': 'cbi-section-descr' }, [_('Selector version ') + s.version + _('. Never enable One Disk while using both slots.')])
            ]));
        }
        draw(data);
        return E('div', { 'class': 'cbi-map' }, [
            E('h2', {}, [_('Dual Boot')]),
            E('div', { 'class': 'cbi-map-descr' }, [_('The router can hold two installations of OpenWrt, each with its own settings.')]),
            panel
        ]);
    }
});
