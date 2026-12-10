(() => {
  const slider = document.getElementById('lift-slider');
  const before = document.getElementById('lift-before');
  const line = document.getElementById('lift-line');
  function reveal() {
    before.style.clipPath = 'inset(0 ' + (100 - slider.valueAsNumber) + '% 0 0)';
    line.style.left = slider.value + '%';
  }
  slider.addEventListener('input', reveal);
  reveal();
})();
