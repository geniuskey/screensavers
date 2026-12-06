/* GALLERY Screensavers — a work's own page: the language switch. */
(function () {
  'use strict';
  var root = document.documentElement;
  var titles = JSON.parse(document.getElementById('page-titles').textContent);
  var buttons = document.querySelectorAll('[data-set-lang]');
  var gallery = document.querySelector('[data-gallery]');
  function setLang(l, save) {
    root.setAttribute('data-lang', l);
    root.lang = l;
    document.title = titles[l];
    buttons.forEach(function (b) { b.setAttribute('aria-pressed', String(b.getAttribute('data-set-lang') === l)); });
    if (gallery) gallery.href = gallery.href.replace(/\/(ko|en)\/art\//, '/' + l + '/art/');
    if (save) try { localStorage.setItem('lang', l); } catch (e) {}
  }
  buttons.forEach(function (b) {
    b.addEventListener('click', function () { setLang(b.getAttribute('data-set-lang'), true); });
  });
  setLang(root.getAttribute('data-lang') === 'en' ? 'en' : 'ko', false);
})();
