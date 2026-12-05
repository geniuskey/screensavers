/* GALLERY Screensavers — page behaviour. */
(function () {
  'use strict';

  var root = document.documentElement;
  var data = JSON.parse(document.getElementById('works-data').textContent);
  var works = data.works;
  var byId = {};
  works.forEach(function (w, i) { w.index = i; byId[w.id] = w; });
  var collections = {};
  data.collections.forEach(function (c, i) { c.no = ['I', 'II', 'III', 'IV', 'V', 'VI'][i]; collections[c.id] = c; });

  var TITLES = {
    ko: 'GALLERY Screensavers — 계산 예술 60점, Windows 화면 보호기로',
    en: 'GALLERY Screensavers — Sixty works of computational art for Windows'
  };

  function lang() { return root.getAttribute('data-lang') === 'en' ? 'en' : 'ko'; }
  function esc(s) {
    return String(s).replace(/[&<>"]/g, function (c) {
      return { '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' }[c];
    });
  }
  function both(o) { return '<span lang="ko">' + esc(o.ko) + '</span><span lang="en">' + esc(o.en) + '</span>'; }
  function kb(n) { return Math.round(n / 1000) + ' KB'; }

  /* ── language ── */
  var langButtons = document.querySelectorAll('[data-set-lang]');
  function setLang(l, save) {
    root.setAttribute('data-lang', l);
    root.lang = l;
    document.title = TITLES[l];
    langButtons.forEach(function (b) { b.setAttribute('aria-pressed', String(b.getAttribute('data-set-lang') === l)); });
    if (save) try { localStorage.setItem('lang', l); } catch (e) {}
    if (current) fillDetail(current);
  }
  langButtons.forEach(function (b) {
    b.addEventListener('click', function () { setLang(b.getAttribute('data-set-lang'), true); });
  });

  /* ── header ── */
  var top = document.querySelector('[data-top]');
  function onScroll() { top.classList.toggle('is-scrolled', window.scrollY > 40); }
  window.addEventListener('scroll', onScroll, { passive: true });
  onScroll();

  /* ── reveals ── */
  var revealer = new IntersectionObserver(function (entries) {
    entries.forEach(function (e) {
      if (e.isIntersecting) {
        e.target.classList.add('is-in');
        revealer.unobserve(e.target);
      }
    });
  }, { rootMargin: '0px 0px -8% 0px', threshold: 0.08 });
  document.querySelectorAll('.reveal').forEach(function (el) { revealer.observe(el); });
  // Stagger the cards of each room a little.
  document.querySelectorAll('.works').forEach(function (list) {
    Array.prototype.forEach.call(list.children, function (li, i) { li.style.setProperty('--d', (i % 4) * 0.08 + 's'); });
  });

  /* ── rooms nav ── */
  var roomLinks = document.querySelectorAll('[data-rooms] a');
  var roomSeen = new IntersectionObserver(function (entries) {
    entries.forEach(function (e) {
      if (!e.isIntersecting) return;
      roomLinks.forEach(function (a) {
        a.setAttribute('aria-current', String(a.getAttribute('href') === '#' + e.target.id));
      });
    });
  }, { rootMargin: '-45% 0px -50% 0px' });
  document.querySelectorAll('.chapter').forEach(function (c) { roomSeen.observe(c); });

  /* ── showcase: the screensaver's own transition, through black ── */
  var SHOWCASE = ['023', '049', '038', '001', '042', '017', '030', '058', '054', '002', '048', '008'];
  var glass = document.querySelector('[data-slides]');
  var capNo = document.querySelector('[data-cap-no]');
  var capTitle = document.querySelector('[data-cap-title]');
  var capBar = document.querySelector('[data-cap-bar]');
  if (glass) {
    var reduce = window.matchMedia('(prefers-reduced-motion: reduce)').matches;
    var slides = SHOWCASE.filter(function (id) { return byId[id]; }).map(function (id) {
      var img = new Image();
      img.alt = '';
      img.decoding = 'async';
      img.dataset.src = 'img/screens/' + id + '.webp';
      glass.appendChild(img);
      return { id: id, img: img };
    });
    var at = -1;
    var timer = 0;
    var running = false;
    var HOLD = 6500;
    var DARK = 1500; // into black, a breath, out again
    var load = function (s) { if (!s.img.src) s.img.src = s.img.dataset.src; };
    var caption = function (s) {
      var w = byId[s.id];
      capNo.textContent = w.id;
      capTitle.style.opacity = '0';
      setTimeout(function () {
        capTitle.innerHTML = both(w.title) + ' <i>' + both(w.variations[0]) + '</i>';
        capTitle.style.opacity = '1';
      }, 300);
    };
    var bar = function () {
      if (!capBar || reduce) return;
      capBar.style.transition = 'none';
      capBar.style.transform = 'scaleX(0)';
      void capBar.offsetWidth;
      capBar.style.transition = 'transform ' + (HOLD + DARK) + 'ms linear';
      capBar.style.transform = 'scaleX(1)';
    };
    var show = function (n) {
      var prev = slides[at];
      at = (n + slides.length) % slides.length;
      var s = slides[at];
      load(s);
      load(slides[(at + 1) % slides.length]);
      if (prev) prev.img.classList.remove('is-on');
      var reveal = function () {
        s.img.classList.add('is-on');
        caption(s);
        bar();
      };
      var wait = prev ? DARK : 0;
      setTimeout(function () {
        if (s.img.complete) reveal();
        else s.img.onload = reveal;
      }, wait);
    };
    var loop = function () {
      show(at + 1);
      timer = setTimeout(loop, HOLD + DARK);
    };
    new IntersectionObserver(function (entries) {
      var on = entries[0].isIntersecting;
      if (on && !running) {
        running = true;
        if (reduce) show(at + 1);
        else loop();
      } else if (!on && running) {
        running = false;
        clearTimeout(timer);
      }
    }, { threshold: 0.2 }).observe(glass);
  }

  /* ── detail dialog ── */
  var dialog = document.querySelector('[data-detail]');
  var $ = function (sel) { return dialog.querySelector(sel); };
  var current = null;
  var returnFocus = null;

  function fillDetail(w) {
    var l = lang();
    var other = l === 'ko' ? 'en' : 'ko';
    var c = collections[w.collection];
    var img = $('[data-d-img]');
    if (img.getAttribute('src') !== 'img/screens/' + w.id + '.webp') {
      img.classList.add('is-loading');
      img.onload = function () { img.classList.remove('is-loading'); };
      img.src = 'img/screens/' + w.id + '.webp';
    }
    img.alt = w.title[l];
    $('[data-d-room]').innerHTML = '<span class="numeral">' + w.id + '</span> · ' +
      (l === 'ko' ? c.no + ' · ' : 'Room ' + c.no + ' · ') + esc(c.title[l]);
    var title = $('[data-d-title]');
    title.textContent = w.title[l];
    title.lang = l;
    $('[data-d-alt]').textContent = w.title[other];
    var tag = $('[data-d-tagline]');
    tag.textContent = w.tagline[l];
    tag.lang = l;
    var desc = $('[data-d-desc]');
    desc.textContent = w.description[l];
    desc.lang = l;
    $('[data-d-vars-label]').textContent = (l === 'ko' ? '변주 ' : 'Variations · ') + w.variations.length;
    $('[data-d-vars]').innerHTML = w.variations.map(function (v) {
      return '<li lang="' + l + '">' + esc(v[l]) + '</li>';
    }).join('');
    var dl = $('[data-d-dl]');
    dl.href = w.url;
    $('[data-d-size]').textContent = '.scr · ' + kb(w.size);
    $('[data-d-gallery]').href = 'https://gallery.euiyun.com/' + l + '/art/' + w.id;
    $('[data-d-file]').textContent = w.file + ' · ' + w.size.toLocaleString('en-US') + ' bytes';
    $('[data-d-count]').textContent = w.id + ' / ' + works[works.length - 1].id;
    // Warm the neighbours.
    [works[(w.index + 1) % works.length], works[(w.index - 1 + works.length) % works.length]].forEach(function (n) {
      var p = new Image();
      p.src = 'img/screens/' + n.id + '.webp';
    });
  }

  function open(id, push) {
    var w = byId[id];
    if (!w) return;
    current = w;
    fillDetail(w);
    if (!dialog.open) {
      returnFocus = document.activeElement;
      dialog.showModal();
      root.classList.add('has-dialog');
    }
    if (push) history.pushState({ work: id }, '', '#' + id);
    else history.replaceState({ work: id }, '', '#' + id);
  }

  function close(fromHistory) {
    if (!dialog.open) return;
    dialog.close();
  }

  dialog.addEventListener('close', function () {
    root.classList.remove('has-dialog');
    current = null;
    if (/^#\d{3}$/.test(location.hash)) history.replaceState(null, '', location.pathname + location.search);
    if (returnFocus && returnFocus.focus) returnFocus.focus({ preventScroll: true });
  });

  document.addEventListener('click', function (e) {
    var a = e.target.closest('[data-work]');
    if (!a || e.metaKey || e.ctrlKey || e.shiftKey) return;
    e.preventDefault();
    open(a.getAttribute('data-work'), true);
  });
  $('[data-close]').addEventListener('click', function () { close(); });
  dialog.addEventListener('click', function (e) {
    // A click on the bare backdrop area closes.
    if (e.target === dialog || e.target.classList.contains('detail-inner')) close();
  });
  function step(d) {
    if (!current) return;
    open(works[(current.index + d + works.length) % works.length].id, false);
  }
  $('[data-prev]').addEventListener('click', function () { step(-1); });
  $('[data-next]').addEventListener('click', function () { step(1); });
  dialog.addEventListener('keydown', function (e) {
    if (e.key === 'ArrowRight') step(1);
    else if (e.key === 'ArrowLeft') step(-1);
  });

  function fromHash() {
    var m = /^#(\d{3})$/.exec(location.hash);
    if (m && byId[m[1]]) open(m[1], false);
    else if (dialog.open) close(true);
  }
  window.addEventListener('popstate', fromHash);
  fromHash();

  setLang(lang(), false);
})();
