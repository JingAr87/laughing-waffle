'use strict';
'require view';
'require rpc';
'require poll';
'require ui';

var callStatus = rpc.declare({
	object: 'zxic_hw',
	method: 'status',
	expect: {}
});

var callHistory = rpc.declare({
	object: 'zxic_hw',
	method: 'history',
	expect: { samples: [] }
});

var callSwitchBand = rpc.declare({
	object: 'zxic_hw',
	method: 'switch_band',
	params: [ 'mode' ],
	expect: {}
});

var callSwitchFwslot = rpc.declare({
	object: 'zxic_hw',
	method: 'switch_fwslot',
	params: [ 'slot' ],
	expect: {}
});

var callSetCpuOc = rpc.declare({
	object: 'zxic_hw',
	method: 'set_cpu_oc',
	params: [ 'mhz', 'apply_on_boot' ],
	expect: {}
});

var callSetGpon = rpc.declare({
	object: 'zxic_hw',
	method: 'set_gpon',
	params: [ 'enabled', 'tx_disable', 'gpon_sn', 'ploam_pwd', 'led_control',
		  'omci_mode', 'omci_hw_ver', 'omci_equip_id', 'omci_sw_ver0', 'omci_sw_ver1', 'omci_reboot' ],
	expect: {}
});

function fmtTemp(mc) {
	if (!mc || mc <= 0) return 'N/A';
	return (mc / 1000).toFixed(1) + ' °C';
}

function tempColor(mc) {
	if (!mc || mc <= 0) return '#888';
	var c = mc / 1000;
	if (c >= 78) return '#d93025';
	if (c >= 65) return '#e37400';
	return '#188038';
}

function fmtUptime(sec) {
	sec = Math.max(0, Math.floor(sec || 0));
	var d = Math.floor(sec / 86400);
	var h = Math.floor((sec % 86400) / 3600);
	var m = Math.floor((sec % 3600) / 60);
	var s = sec % 60;
	if (d > 0) return d + 'd ' + h + 'h ' + m + 'm';
	if (h > 0) return h + 'h ' + m + 'm';
	if (m > 0) return m + 'm ' + s + 's';
	return s + 's';
}

function fmtNum(v) {
	var n = Number(v || 0);
	return isNaN(n) ? String(v || 0) : n.toLocaleString();
}

function parseCpuTicks(str) {
	if (!str) return null;
	var p = str.trim().split(/\s+/).map(Number);
	if (p.length < 4) return null;
	var idle = (p[3] || 0) + (p[4] || 0);
	var total = 0;
	for (var i = 0; i < p.length; i++) total += (p[i] || 0);
	return { idle: idle, total: total };
}

function calcCpuPct(prev, cur) {
	if (!prev || !cur) return 0;
	var dt = cur.total - prev.total;
	var di = cur.idle - prev.idle;
	if (dt <= 0) return 0;
	return Math.max(0, Math.min(100, Math.round(((dt - di) * 100) / dt)));
}

function buildTempSvg(samples) {
	var W = 680, H = 200;
	var padL = 44, padR = 16, padT = 16, padB = 28;
	var pw = W - padL - padR;
	var ph = H - padT - padB;

	var ns = 'http://www.w3.org/2000/svg';
	var svg = document.createElementNS(ns, 'svg');
	svg.setAttribute('viewBox', '0 0 ' + W + ' ' + H);
	svg.setAttribute('style', 'width:100%;max-width:760px;height:auto;display:block;background:#fafafa;border:1px solid #ddd;border-radius:6px;');

	if (!samples || samples.length === 0) {
		var txt = document.createElementNS(ns, 'text');
		txt.setAttribute('x', W / 2);
		txt.setAttribute('y', H / 2);
		txt.setAttribute('text-anchor', 'middle');
		txt.setAttribute('fill', '#666');
		txt.setAttribute('font-size', '13');
		txt.textContent = 'Collecting temperature samples...';
		svg.appendChild(txt);
		return svg;
	}

	var minC = 30, maxC = 85;
	for (var i = 0; i < samples.length; i++) {
		for (var j = 1; j <= 3; j++) {
			var c = (samples[i][j] || 0) / 1000;
			if (c > 0) {
				if (c < minC + 5) minC = Math.max(0, Math.floor(c / 5) * 5 - 5);
				if (c > maxC - 5) maxC = Math.ceil(c / 5) * 5 + 5;
			}
		}
	}

	var minT = samples[0][0];
	var maxT = samples[samples.length - 1][0];
	if (maxT <= minT) maxT = minT + 15;

	function sx(t) { return padL + ((t - minT) / (maxT - minT)) * pw; }
	function sy(c) { return padT + (1 - (c - minC) / (maxC - minC)) * ph; }

	// Horizontal gridlines & Y labels
	var steps = 4;
	for (var k = 0; k <= steps; k++) {
		var val = minC + ((maxC - minC) * k) / steps;
		var y = sy(val);
		var line = document.createElementNS(ns, 'line');
		line.setAttribute('x1', padL); line.setAttribute('x2', W - padR);
		line.setAttribute('y1', y); line.setAttribute('y2', y);
		line.setAttribute('stroke', '#e5e5e5'); line.setAttribute('stroke-width', '1');
		svg.appendChild(line);

		var lbl = document.createElementNS(ns, 'text');
		lbl.setAttribute('x', padL - 6); lbl.setAttribute('y', y + 4);
		lbl.setAttribute('text-anchor', 'end'); lbl.setAttribute('fill', '#666');
		lbl.setAttribute('font-size', '11');
		lbl.textContent = Math.round(val) + '°C';
		svg.appendChild(lbl);
	}

	// X-axis uptime labels
	var xMarks = [0, 0.5, 1];
	for (var m = 0; m < xMarks.length; m++) {
		var tVal = minT + (maxT - minT) * xMarks[m];
		var x = sx(tVal);
		var xl = document.createElementNS(ns, 'text');
		xl.setAttribute('x', x); xl.setAttribute('y', H - 8);
		xl.setAttribute('text-anchor', m === 0 ? 'start' : (m === 2 ? 'end' : 'middle'));
		xl.setAttribute('fill', '#666'); xl.setAttribute('font-size', '11');
		xl.textContent = fmtUptime(tVal);
		svg.appendChild(xl);
	}

	var series = [
		{ idx: 1, color: '#1a73e8', name: 'SoC' },
		{ idx: 2, color: '#e37400', name: 'Wi-Fi PHY0' },
		{ idx: 3, color: '#a142f4', name: 'Wi-Fi PHY1' }
	];

	series.forEach(function(s) {
		var pts = [];
		for (var i = 0; i < samples.length; i++) {
			var c = (samples[i][s.idx] || 0) / 1000;
			if (c > 0)
				pts.push(sx(samples[i][0]).toFixed(1) + ',' + sy(c).toFixed(1));
		}
		if (pts.length === 1) {
			var xy = pts[0].split(',');
			var dot = document.createElementNS(ns, 'circle');
			dot.setAttribute('cx', xy[0]); dot.setAttribute('cy', xy[1]);
			dot.setAttribute('r', '3.5'); dot.setAttribute('fill', s.color);
			svg.appendChild(dot);
		} else if (pts.length > 1) {
			var pl = document.createElementNS(ns, 'polyline');
			pl.setAttribute('fill', 'none');
			pl.setAttribute('stroke', s.color);
			pl.setAttribute('stroke-width', '2');
			pl.setAttribute('points', pts.join(' '));
			svg.appendChild(pl);
		}
	});

	return svg;
}

return view.extend({
	prevCpu: null,
	prevIdm: null,
	prevTime: 0,

	load: function() {
		return Promise.all([ callStatus(), callHistory() ]);
	},

	renderBar: function(label, pct) {
		var color = pct >= 85 ? '#d93025' : (pct >= 60 ? '#e37400' : '#1a73e8');
		return E('div', { 'style': 'margin-bottom:8px;' }, [
			E('div', { 'style': 'display:flex;justify-content:space-between;font-size:12px;margin-bottom:3px;' }, [
				E('strong', {}, label),
				E('span', {}, pct + '%')
			]),
			E('div', { 'style': 'background:#e8eaed;border-radius:4px;height:10px;overflow:hidden;' }, [
				E('div', { 'style': 'width:' + pct + '%;height:100%;background:' + color + ';transition:width 0.3s;' })
			])
		]);
	},

	updateView: function(st, hist) {
		var now = Date.now();
		var dtSec = this.prevTime ? Math.max(0.5, (now - this.prevTime) / 1000) : 0;

		var curCpu = {
			total: parseCpuTicks(st.cpu && st.cpu.total),
			cpu0: parseCpuTicks(st.cpu && st.cpu.cpu0),
			cpu1: parseCpuTicks(st.cpu && st.cpu.cpu1)
		};
		var pctTot = this.prevCpu ? calcCpuPct(this.prevCpu.total, curCpu.total) : 0;
		var pct0 = this.prevCpu ? calcCpuPct(this.prevCpu.cpu0, curCpu.cpu0) : 0;
		var pct1 = this.prevCpu ? calcCpuPct(this.prevCpu.cpu1, curCpu.cpu1) : 0;
		this.prevCpu = curCpu;

		var rxNow = Number((st.idm && st.idm.idm_rx_pkts) || 0) + Number((st.idm && st.idm.wed_tx) || 0);
		var txNow = Number((st.idm && st.idm.idm_tx_l3) || 0);
		var rxPps = (this.prevIdm && dtSec > 0) ? Math.max(0, Math.round((rxNow - this.prevIdm.rx) / dtSec)) : 0;
		var txPps = (this.prevIdm && dtSec > 0) ? Math.max(0, Math.round((txNow - this.prevIdm.tx) / dtSec)) : 0;
		this.prevIdm = { rx: rxNow, tx: txNow };
		this.prevTime = now;

		// Header meta
		var hdr = document.getElementById('zxic-meta');
		if (hdr) {
			var mhzStr = (st.cpu_oc && st.cpu_oc.current_mhz) ? ('  |  CPU: ' + st.cpu_oc.current_mhz + ' MHz') : '';
			hdr.textContent = (st.board || 'ZXIC') + mhzStr + '  |  Uptime: ' + fmtUptime(st.uptime) + '  |  Load: ' + (st.loadavg || '');
		}

		// Thermal cards
		var tc = document.getElementById('zxic-temps');
		if (tc && st.temps) {
			var cards = [
				{ label: 'SoC (ZX279128)', mc: st.temps.soc_mc, dot: '#1a73e8' },
				{ label: 'Wi-Fi PHY0 (2.4 GHz)', mc: st.temps.wifi0_mc, dot: '#e37400' },
				{ label: 'Wi-Fi PHY1 (5 / 6 GHz)', mc: st.temps.wifi1_mc, dot: '#a142f4' }
			];
			tc.innerHTML = '';
			cards.forEach(function(c) {
				tc.appendChild(E('div', {
					'style': 'flex:1;min-width:170px;padding:12px 14px;border:1px solid #ddd;border-radius:6px;background:#fff;'
				}, [
					E('div', { 'style': 'font-size:12px;color:#555;display:flex;align-items:center;gap:6px;' }, [
						E('span', { 'style': 'display:inline-block;width:10px;height:10px;border-radius:50%;background:' + c.dot + ';' }),
						c.label
					]),
					E('div', { 'style': 'font-size:24px;font-weight:700;margin-top:4px;color:' + tempColor(c.mc) + ';' }, fmtTemp(c.mc))
				]));
			});
		}

		// Temp chart
		var ch = document.getElementById('zxic-chart');
		if (ch) {
			var samples = Array.isArray(hist) ? hist.slice() : [];
			if (st.temps && st.uptime) {
				samples.push([st.uptime, st.temps.soc_mc || 0, st.temps.wifi0_mc || 0, st.temps.wifi1_mc || 0]);
			}
			ch.innerHTML = '';
			ch.appendChild(buildTempSvg(samples));
		}

		// CPU + IRQs
		var cpuBox = document.getElementById('zxic-cpu');
		if (cpuBox) {
			cpuBox.innerHTML = '';
			cpuBox.appendChild(this.renderBar('Total CPU', pctTot));
			cpuBox.appendChild(this.renderBar('CPU 0 (mt7915e Wi-Fi)', pct0));
			cpuBox.appendChild(this.renderBar('CPU 1 (IDM / GMAC)', pct1));
		}

		var irqBox = document.getElementById('zxic-irqs');
		if (irqBox && st.irqs) {
			irqBox.innerHTML = '';
			irqBox.appendChild(E('table', { 'class': 'table' }, [
				E('tr', { 'class': 'tr table-titles' }, [
					E('th', { 'class': 'th' }, 'IRQ Source'),
					E('th', { 'class': 'th' }, 'CPU 0'),
					E('th', { 'class': 'th' }, 'CPU 1')
				]),
				E('tr', { 'class': 'tr' }, [
					E('td', { 'class': 'td' }, 'zx279128s-idm'),
					E('td', { 'class': 'td' }, fmtNum(st.irqs.idm_cpu0)),
					E('td', { 'class': 'td' }, fmtNum(st.irqs.idm_cpu1))
				]),
				E('tr', { 'class': 'tr' }, [
					E('td', { 'class': 'td' }, 'mt7915e (Wi-Fi)'),
					E('td', { 'class': 'td' }, fmtNum(st.irqs.wifi_cpu0)),
					E('td', { 'class': 'td' }, fmtNum(st.irqs.wifi_cpu1))
				]),
				E('tr', { 'class': 'tr' }, [
					E('td', { 'class': 'td' }, '92000000.ethernet'),
					E('td', { 'class': 'td' }, fmtNum(st.irqs.eth_cpu0)),
					E('td', { 'class': 'td' }, fmtNum(st.irqs.eth_cpu1))
				])
			]));
		}

		// IDM + PPE counters
		var idmBox = document.getElementById('zxic-idm');
		if (idmBox && st.idm) {
			var d = st.idm;
			idmBox.innerHTML = '';
			idmBox.appendChild(E('table', { 'class': 'table' }, [
				E('tr', { 'class': 'tr' }, [
					E('td', { 'class': 'td', 'style': 'width:26%;font-weight:600;' }, 'HW PPE Status'),
					E('td', { 'class': 'td' }, (d.ppe_active ? 'Active' : 'Inactive') + ' (' + d.ppe_flows + ' active flows)'),
					E('td', { 'class': 'td', 'style': 'width:26%;font-weight:600;' }, 'Bound Wi-Fi Devs'),
					E('td', { 'class': 'td' }, d.wifi_devs || '(none)')
				]),
				E('tr', { 'class': 'tr' }, [
					E('td', { 'class': 'td', 'style': 'font-weight:600;' }, 'IDM RX (DL Offload)'),
					E('td', { 'class': 'td' }, fmtNum(d.idm_rx_pkts) + ' pkts (' + fmtNum(rxPps) + ' pps)'),
					E('td', { 'class': 'td', 'style': 'font-weight:600;' }, 'IDM TX L3 (UL Offload)'),
					E('td', { 'class': 'td' }, fmtNum(d.idm_tx_l3) + ' pkts (' + fmtNum(txPps) + ' pps)')
				]),
				E('tr', { 'class': 'tr' }, [
					E('td', { 'class': 'td', 'style': 'font-weight:600;' }, 'Mini-WED DL / UL'),
					E('td', { 'class': 'td' }, (d.wed_en ? 'Active' : 'Off') + ' (DL ' + fmtNum(d.wed_tx) + ' / UL ' + fmtNum(d.wed_rx) + ')'),
					E('td', { 'class': 'td', 'style': 'font-weight:600;' }, 'IDM L2 / L3 UL Total'),
					E('td', { 'class': 'td' }, fmtNum(d.idm_tx_l2) + ' L2 / ' + fmtNum(d.idm_tx_l3) + ' L3 (' + fmtNum(txPps) + ' pps)')
				]),
				E('tr', { 'class': 'tr' }, [
					E('td', { 'class': 'td', 'style': 'font-weight:600;' }, 'IDM Drops / TX Full'),
					E('td', { 'class': 'td' }, fmtNum(d.idm_rx_drop) + ' drops / ' + fmtNum(d.idm_tx_full) + ' full'),
					E('td', { 'class': 'td', 'style': 'font-weight:600;' }, 'CPU GMAC TX / Resets'),
					E('td', { 'class': 'td' }, fmtNum(d.tx_submitted) + ' pkts / ' + d.hw_resets + ' resets')
				])
			]));
		}

		// CPU Overclocking
		var ocBox = document.getElementById('zxic-oc');
		if (ocBox && st.cpu_oc) {
			var oc = st.cpu_oc;
			ocBox.innerHTML = '';
			if (!oc.supported) {
				ocBox.appendChild(E('p', { 'style': 'color:#666;' }, 'CPU frequency scaling (/sys/kernel/zx_cpu_mhz) is not enabled in this kernel.'));
			} else {
				var curMhz = Number(oc.current_mhz || 1000);
				var badgeColor = curMhz > 1400 ? '#d93025' : (curMhz > 1000 ? '#e37400' : '#188038');
				ocBox.appendChild(E('div', { 'style': 'margin-bottom:10px;display:flex;align-items:center;gap:12px;flex-wrap:wrap;' }, [
					E('span', { 'style': 'font-weight:600;' }, 'Current CPU Clock (PLL_A9):'),
					E('span', {
						'style': 'display:inline-block;padding:2px 10px;border-radius:4px;font-weight:700;color:#fff;background:' + badgeColor + ';'
					}, curMhz + ' MHz' + (curMhz === 1000 ? ' (Stock)' : ' (+' + Math.round((curMhz - 1000) / 10) + '%)')),
					E('span', { 'style': 'color:#555;font-size:12px;' },
						'Apply on boot (15s delay): ' + (oc.apply_on_boot ? ('Enabled (' + oc.saved_mhz + ' MHz)') : 'Disabled (boots at 1000 MHz)'))
				]));
				var presets = [1000, 1200, 1300, 1400, 1500];
				var btns = presets.map(function(mhz) {
					return E('button', {
						'class': 'btn cbi-button ' + (mhz === curMhz ? 'cbi-button-apply' : 'cbi-button-neutral'),
						'disabled': mhz === curMhz ? 'disabled' : null,
						'click': function() {
							if (mhz > 1400 && !confirm('Set CPU clock to ' + mhz + ' MHz? Stability varies by silicon; watchdog will reboot to 1000 MHz if unstable.')) return;
							callSetCpuOc(mhz, oc.apply_on_boot ? 1 : 0).then(function(res) {
								ui.addNotification(null, E('p', res.message || res.error || 'Done'), res.ok ? 'info' : 'danger');
							});
						}
					}, mhz + ' MHz' + (mhz === 1000 ? ' (Stock)' : ''));
				});
				btns.push(E('button', {
					'class': 'btn cbi-button ' + (oc.apply_on_boot ? 'cbi-button-negative' : 'cbi-button-action'),
					'click': function() {
						var next = oc.apply_on_boot ? 0 : 1;
						if (next && !confirm('Apply ' + curMhz + ' MHz automatically 15s after boot? Only enable after stress-testing stability!')) return;
						callSetCpuOc(curMhz, next).then(function(res) {
							ui.addNotification(null, E('p', next ? ('Saved ' + curMhz + ' MHz for boot (15s delay).') : 'Disabled boot overclock (will boot at 1000 MHz).'), res.ok ? 'info' : 'danger');
						});
					}
				}, oc.apply_on_boot ? 'Disable Apply on Boot' : 'Save Current for Boot'));
				ocBox.appendChild(E('div', { 'style': 'display:flex;gap:8px;flex-wrap:wrap;' }, btns));
			}
		}

		// 5G / 6G Band Switcher
		var b6Box = document.getElementById('zxic-band6g');
		if (b6Box && st.band6g) {
			var b = st.band6g;
			b6Box.innerHTML = '';
			if (!b.supported) {
				b6Box.appendChild(E('p', { 'style': 'color:#666;' }, '6 GHz (Wi-Fi 6E) band switching is only supported on MT7916AN + MT7976DN boards (e.g. ZTE F6600P).'));
			} else {
				var is6g = (b.enable_6ghz === 'Y' || b.eeprom_byte === '0xdb' || b.band === '6g');
				b6Box.appendChild(E('div', { 'style': 'margin-bottom:10px;' }, [
					E('span', { 'style': 'font-weight:600;' }, 'Current Radio 1 Mode: '),
					E('span', {
						'style': 'display:inline-block;padding:2px 8px;border-radius:4px;font-weight:700;color:#fff;background:' + (is6g ? '#a142f4' : '#1a73e8') + ';'
					}, is6g ? '6 GHz (Wi-Fi 6E)' : '5 GHz (Wi-Fi 6)'),
					E('span', { 'style': 'margin-left:12px;color:#555;font-size:12px;' },
						'Band: ' + (b.band || '-') + ' | Ch: ' + (b.channel || '-') + ' | Width: ' + (b.htmode || '-') +
						' | EEPROM[0x191]: ' + (b.eeprom_byte || '-') + ' | enable_6ghz=' + (b.enable_6ghz || '-'))
				]));
				b6Box.appendChild(E('div', { 'style': 'display:flex;gap:10px;flex-wrap:wrap;' }, [
					E('button', {
						'class': 'btn cbi-button cbi-button-action',
						'disabled': !is6g ? 'disabled' : null,
						'click': function() {
							if (!confirm('Switch Radio 1 back to 5 GHz (Ch 36, HE160)? Wi-Fi will briefly reconnect (~10s + DFS CAC).')) return;
							callSwitchBand('5g').then(function(res) {
								ui.addNotification(null, E('p', res.message || res.error || 'Switching to 5 GHz...'), 'info');
							});
						}
					}, 'Switch to 5 GHz (Ch 36 HE160)'),
					E('button', {
						'class': 'btn cbi-button cbi-button-apply',
						'disabled': is6g ? 'disabled' : null,
						'click': function() {
							if (!confirm('Switch Radio 1 to Experimental 6 GHz (Ch 37 PSC, HE160, WPA3-SAE)? Note: 5 GHz clients will disconnect; requires Wi-Fi 6E client.')) return;
							callSwitchBand('6g').then(function(res) {
								ui.addNotification(null, E('p', res.message || res.error || 'Switching to 6 GHz...'), 'info');
							});
						}
					}, 'Switch to 6 GHz Experimental (Ch 37 HE160 SAE)')
				]));
			}
		}

		// Opt-in GPON Optics & MAC status (F6600P only)
		var gponSec = document.getElementById('zxic-gpon-sec');
		var gponBox = document.getElementById('zxic-gpon');
		var gponCfg = document.getElementById('zxic-gpon-cfg');
		if (gponSec && gponBox && st.gpon) {
			var g = st.gpon;
			if (!g.supported) {
				gponSec.style.display = 'none';
			} else {
				gponSec.style.display = '';
				gponBox.innerHTML = '';
				var isEn = !!g.enabled;

				// Populate static settings form once so live polling never clobbers user typing
				if (gponCfg && !gponCfg.dataset.init) {
					gponCfg.dataset.init = '1';
					var snIn = E('input', { 'type': 'text', 'id': 'zxic-gpon-sn', 'class': 'cbi-input-text', 'style': 'width:160px;', 'value': g.cfg_sn || 'auto', 'placeholder': 'auto or ZTEGxxxxxxxx' });
					var pwdIn = E('input', { 'type': 'text', 'id': 'zxic-gpon-pwd', 'class': 'cbi-input-text', 'style': 'width:170px;', 'value': g.cfg_pwd || '', 'placeholder': 'ASCII (<=10) or hex' });
					var txChk = E('input', { 'type': 'checkbox', 'id': 'zxic-gpon-tx', 'checked': (g.cfg_tx_disable === 0) ? 'checked' : null });
					var ledChk = E('input', { 'type': 'checkbox', 'id': 'zxic-gpon-led', 'checked': (g.cfg_led_control !== 0) ? 'checked' : null });

					var modeSel = E('select', { 'id': 'zxic-gpon-omci-mode', 'class': 'cbi-input-select', 'style': 'width:210px;' }, [
						E('option', { 'value': 'sfu', 'selected': (g.cfg_omci_mode !== 'hgu') ? 'selected' : null }, 'SFU / Bridge (ME 11 PPTP ETH)'),
						E('option', { 'value': 'hgu', 'selected': (g.cfg_omci_mode === 'hgu') ? 'selected' : null }, 'HGU / Router (ME 329 VEIP)')
					]);
					var hwIn = E('input', { 'type': 'text', 'id': 'zxic-gpon-omci-hw', 'class': 'cbi-input-text', 'maxlength': '14', 'style': 'width:130px;', 'value': g.cfg_omci_hw_ver || 'V9.1.10', 'placeholder': 'V9.1.10' });
					var eqIn = E('input', { 'type': 'text', 'id': 'zxic-gpon-omci-eq', 'class': 'cbi-input-text', 'maxlength': '20', 'style': 'width:140px;', 'value': g.cfg_omci_equip_id || 'F6600P', 'placeholder': 'F6600P / HG8240H' });
					var sw0In = E('input', { 'type': 'text', 'id': 'zxic-gpon-omci-sw0', 'class': 'cbi-input-text', 'maxlength': '14', 'style': 'width:130px;', 'value': g.cfg_omci_sw_ver0 || 'V9.1.10', 'placeholder': 'V9.1.10' });
					var sw1In = E('input', { 'type': 'text', 'id': 'zxic-gpon-omci-sw1', 'class': 'cbi-input-text', 'maxlength': '14', 'style': 'width:130px;', 'value': g.cfg_omci_sw_ver1 || 'V9.1.10', 'placeholder': 'V9.1.10' });
					var rebChk = E('input', { 'type': 'checkbox', 'id': 'zxic-gpon-omci-reb', 'checked': (g.cfg_omci_reboot === 1) ? 'checked' : null });

					gponCfg.appendChild(E('div', { 'style': 'margin-bottom:10px;padding:10px 12px;border:1px solid #ddd;border-radius:4px;' }, [
						E('div', { 'style': 'display:flex;align-items:center;gap:12px;flex-wrap:wrap;margin-bottom:8px;' }, [
							E('label', { 'style': 'font-weight:600;' }, ['Serial (SN): ', snIn]),
							E('label', { 'style': 'font-weight:600;' }, ['PLOAM Password: ', pwdIn]),
							E('label', { 'style': 'font-weight:600;display:inline-flex;align-items:center;gap:4px;' }, [txChk, 'TX Laser ON']),
							E('label', { 'style': 'font-weight:600;display:inline-flex;align-items:center;gap:4px;' }, [ledChk, 'PON/LOS LEDs'])
						]),
						E('div', { 'style': 'display:flex;align-items:center;gap:12px;flex-wrap:wrap;padding-top:8px;border-top:1px solid #eee;' }, [
							E('label', { 'style': 'font-weight:600;' }, ['OMCI Mode: ', modeSel]),
							E('label', { 'style': 'font-weight:600;' }, ['HW Ver (ME 256): ', hwIn]),
							E('label', { 'style': 'font-weight:600;' }, ['Equip ID (ME 257): ', eqIn]),
							E('label', { 'style': 'font-weight:600;' }, ['SW0 (ME 7): ', sw0In]),
							E('label', { 'style': 'font-weight:600;' }, ['SW1 (ME 7): ', sw1In]),
							E('label', { 'style': 'font-weight:600;display:inline-flex;align-items:center;gap:4px;' }, [rebChk, 'Allow OLT Reboot']),
							E('button', {
								'class': 'btn cbi-button cbi-button-apply',
								'click': function() {
									var sn = (document.getElementById('zxic-gpon-sn').value || 'auto').trim();
									var pwd = document.getElementById('zxic-gpon-pwd').value || '';
									var txDis = document.getElementById('zxic-gpon-tx').checked ? 0 : 1;
									var ledEn = document.getElementById('zxic-gpon-led').checked ? 1 : 0;
									var omciMode = document.getElementById('zxic-gpon-omci-mode').value || 'sfu';
									var omciHw = (document.getElementById('zxic-gpon-omci-hw').value || 'V9.1.10').trim();
									var omciEq = (document.getElementById('zxic-gpon-omci-eq').value || 'F6600P').trim();
									var omciSw0 = (document.getElementById('zxic-gpon-omci-sw0').value || 'V9.1.10').trim();
									var omciSw1 = (document.getElementById('zxic-gpon-omci-sw1').value || 'V9.1.10').trim();
									var omciReb = document.getElementById('zxic-gpon-omci-reb').checked ? 1 : 0;
									callSetGpon(1, txDis, sn, pwd, ledEn, omciMode, omciHw, omciEq, omciSw0, omciSw1, omciReb).then(function(res) {
										ui.addNotification(null, E('p', res.message || res.error || 'Saved'), res.ok ? 'info' : 'danger');
									});
								}
							}, 'Save & Apply GPON')
						])
					]));
				}

				gponBox.appendChild(E('div', { 'style': 'margin-bottom:10px;display:flex;align-items:center;gap:12px;flex-wrap:wrap;' }, [
					E('span', { 'style': 'font-weight:600;' }, 'GPON Subsystem (Opt-In):'),
					E('span', {
						'style': 'display:inline-block;padding:2px 10px;border-radius:4px;font-weight:700;color:#fff;background:' + (isEn ? '#188038' : '#666') + ';'
					}, isEn ? 'Enabled' : 'Disabled (0 RAM / Modules Unloaded)'),
					E('button', {
						'class': 'btn cbi-button ' + (isEn ? 'cbi-button-negative' : 'cbi-button-apply'),
						'click': function() {
							var next = isEn ? 0 : 1;
							var sn = (document.getElementById('zxic-gpon-sn') && document.getElementById('zxic-gpon-sn').value.trim()) || g.cfg_sn || 'auto';
							var pwd = (document.getElementById('zxic-gpon-pwd') && document.getElementById('zxic-gpon-pwd').value) || '';
							var txDis = (document.getElementById('zxic-gpon-tx') && document.getElementById('zxic-gpon-tx').checked) ? 0 : 1;
							var ledEn = (document.getElementById('zxic-gpon-led') && !document.getElementById('zxic-gpon-led').checked) ? 0 : 1;
							var omciMode = (document.getElementById('zxic-gpon-omci-mode') && document.getElementById('zxic-gpon-omci-mode').value) || g.cfg_omci_mode || 'sfu';
							var omciHw = (document.getElementById('zxic-gpon-omci-hw') && document.getElementById('zxic-gpon-omci-hw').value.trim()) || g.cfg_omci_hw_ver || 'V9.1.10';
							var omciEq = (document.getElementById('zxic-gpon-omci-eq') && document.getElementById('zxic-gpon-omci-eq').value.trim()) || g.cfg_omci_equip_id || 'F6600P';
							var omciSw0 = (document.getElementById('zxic-gpon-omci-sw0') && document.getElementById('zxic-gpon-omci-sw0').value.trim()) || g.cfg_omci_sw_ver0 || 'V9.1.10';
							var omciSw1 = (document.getElementById('zxic-gpon-omci-sw1') && document.getElementById('zxic-gpon-omci-sw1').value.trim()) || g.cfg_omci_sw_ver1 || 'V9.1.10';
							var omciReb = (document.getElementById('zxic-gpon-omci-reb') && document.getElementById('zxic-gpon-omci-reb').checked) ? 1 : 0;
							callSetGpon(next, next ? txDis : 1, sn, pwd, ledEn, omciMode, omciHw, omciEq, omciSw0, omciSw1, omciReb).then(function(res) {
								ui.addNotification(null, E('p', res.message || res.error || 'Done'), res.ok ? 'info' : 'danger');
							});
						}
					}, isEn ? 'Disable GPON' : 'Enable GPON')
				]));

				if (isEn) {
					var ddm = null;
					try { if (g.ddm_json) ddm = JSON.parse(g.ddm_json); } catch (e) {}
					var rows = [];
					if (ddm) {
						rows.push(E('tr', { 'class': 'tr' }, [
							E('td', { 'class': 'td', 'style': 'width:24%;font-weight:600;' }, 'Transceiver (BoB)'),
							E('td', { 'class': 'td' }, (ddm.vendor || '-') + ' ' + (ddm.part || '')),
							E('td', { 'class': 'td', 'style': 'width:24%;font-weight:600;' }, 'Module Temp / VCC'),
							E('td', { 'class': 'td' }, Number(ddm.temp_c).toFixed(2) + ' °C  /  ' + Number(ddm.vcc_v).toFixed(3) + ' V')
						]));
						rows.push(E('tr', { 'class': 'tr' }, [
							E('td', { 'class': 'td', 'style': 'font-weight:600;' }, 'RX Optical Power'),
							E('td', { 'class': 'td' }, Number(ddm.rx_dbm).toFixed(2) + ' dBm'),
							E('td', { 'class': 'td', 'style': 'font-weight:600;' }, 'TX Optical Power / Bias'),
							E('td', { 'class': 'td' }, Number(ddm.tx_dbm).toFixed(2) + ' dBm  (' + Number(ddm.bias_ma).toFixed(2) + ' mA)')
						]));
						rows.push(E('tr', { 'class': 'tr' }, [
							E('td', { 'class': 'td', 'style': 'font-weight:600;' }, 'Optical Flags'),
							E('td', { 'class': 'td', 'colspan': '3' },
								'TX_DISABLE=' + (ddm.tx_disable ? 'ON (Safe)' : 'OFF') +
								'  |  RX_SD=' + (ddm.rx_sd ? '1' : '0') +
								'  |  LOS=' + (ddm.los ? '1' : '0') +
								'  |  TX_FAULT=' + (ddm.tx_fault ? '1' : '0') +
								'  (' + (ddm.status_reg || '') + ')')
						]));
					} else {
						rows.push(E('tr', { 'class': 'tr' }, [
							E('td', { 'class': 'td', 'colspan': '4', 'style': 'color:#666;' }, 'Waiting for /dev/i2c-0 DDM readout...')
						]));
					}
					if (g.mac_loaded) {
						rows.push(E('tr', { 'class': 'tr' }, [
							E('td', { 'class': 'td', 'style': 'font-weight:600;' }, 'GPON MAC State / ONU-ID'),
							E('td', { 'class': 'td' }, (g.mac_state || 'O1') + '  (ONU-ID: ' + (g.onu_id || 'unassigned') + ', OMCC: ' + (g.omcc_port || '0') + ', SERDES: ' + (g.serdes_ready === '1' ? 'Ready' : 'No Sync') + ')'),
							E('td', { 'class': 'td', 'style': 'font-weight:600;' }, 'Serial / T-CONT / GEM'),
							E('td', { 'class': 'td' }, (g.serial || '-') + '  |  T-CONT ' + (g.tcont || '0') + ' / GEM ' + (g.gem_port || '0') + '  (PLOAM RX ' + (g.rx_ploam_cnt || '0') + ' / TX ' + (g.tx_ploam_cnt || '0') + ')')
						]));
					}
					gponBox.appendChild(E('table', { 'class': 'table' }, rows));
				}
			}
		}

		// Dual-slot firmware status
		var fwBox = document.getElementById('zxic-fwslot');
		if (fwBox && st.fwslot) {
			fwBox.innerHTML = '';
			fwBox.appendChild(E('div', { 'style': 'margin-bottom:8px;' }, [
				E('strong', {}, 'Active U-Boot Slot: '),
				E('span', { 'style': 'font-weight:700;color:#188038;' }, st.fwslot.active || 'unknown')
			]));
			if (st.fwslot.raw) {
				fwBox.appendChild(E('pre', { 'style': 'background:#f5f5f5;padding:8px 10px;border-radius:4px;font-size:12px;overflow-x:auto;' }, st.fwslot.raw));
			}
			fwBox.appendChild(E('div', { 'style': 'display:flex;gap:10px;margin-top:8px;' }, [
				E('button', {
					'class': 'btn cbi-button cbi-button-neutral',
					'click': function() {
						if (!confirm('Set U-Boot active boot slot to Slot 0 (OpenWrt)? Takes effect on next reboot.')) return;
						callSwitchFwslot('openwrt').then(function(res) {
							ui.addNotification(null, E('p', res.message || res.error || 'Done'), res.ok ? 'info' : 'danger');
						});
					}
				}, 'Select Slot 0 (OpenWrt)'),
				E('button', {
					'class': 'btn cbi-button cbi-button-negative',
					'click': function() {
						if (!confirm('Set U-Boot active boot slot to Slot 1 (Stock)? Make sure Stock firmware is present in Slot 1 before rebooting!')) return;
						callSwitchFwslot('stock').then(function(res) {
							ui.addNotification(null, E('p', res.message || res.error || 'Done'), res.ok ? 'info' : 'danger');
						});
					}
				}, 'Select Slot 1 (Stock)')
			]));
		}
	},

	render: function(data) {
		var st = data[0] || {};
		var hist = data[1] || [];
		var self = this;

		var root = E('div', { 'class': 'cbi-map' }, [
			E('h2', {}, 'ZXIC Hardware Monitor & Controls'),
			E('div', { 'id': 'zxic-meta', 'style': 'color:#555;margin-bottom:14px;font-size:13px;' }, ''),

			E('div', { 'class': 'cbi-section' }, [
				E('h3', {}, 'Temperatures (Live & Since Startup)'),
				E('div', { 'id': 'zxic-temps', 'style': 'display:flex;gap:12px;flex-wrap:wrap;margin-bottom:12px;' }),
				E('div', { 'id': 'zxic-chart' })
			]),

			E('div', { 'class': 'cbi-section' }, [
				E('h3', {}, 'CPU Load & IRQ Distribution'),
				E('div', { 'style': 'display:flex;gap:20px;flex-wrap:wrap;' }, [
					E('div', { 'id': 'zxic-cpu', 'style': 'flex:1;min-width:240px;' }),
					E('div', { 'id': 'zxic-irqs', 'style': 'flex:1;min-width:260px;' })
				])
			]),

			E('div', { 'class': 'cbi-section' }, [
				E('h3', {}, 'CPU Overclocking (ZX279128S/R PLL_A9)'),
				E('div', { 'id': 'zxic-oc' })
			]),

			E('div', { 'class': 'cbi-section' }, [
				E('h3', {}, 'IDM + PPE + Mini-WED Hardware Offload Counters'),
				E('div', { 'id': 'zxic-idm' })
			]),

			E('div', { 'class': 'cbi-section' }, [
				E('h3', {}, 'Radio 1 Band Switcher (5 GHz ↔ 6 GHz Wi-Fi 6E)'),
				E('div', { 'id': 'zxic-band6g' })
			]),

			E('div', { 'class': 'cbi-section', 'id': 'zxic-gpon-sec', 'style': 'display:none;' }, [
				E('h3', {}, 'GPON Optics & MAC Status (Opt-In)'),
				E('div', { 'id': 'zxic-gpon' }),
				E('div', { 'id': 'zxic-gpon-cfg' })
			]),

			E('div', { 'class': 'cbi-section' }, [
				E('h3', {}, 'Dual-Slot Firmware Status (U-Boot)'),
				E('div', { 'id': 'zxic-fwslot' })
			])
		]);

		setTimeout(function() { self.updateView(st, hist); }, 0);

		poll.add(function() {
			return Promise.all([ callStatus(), callHistory() ]).then(function(res) {
				self.updateView(res[0] || {}, res[1] || []);
			});
		}, 2);

		return root;
	},

	handleSaveApply: null,
	handleSave: null,
	handleReset: null
});
