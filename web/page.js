"use strict";

for (const button of document.querySelectorAll("[data-open]")) {
  button.addEventListener("click", () => document.getElementById(button.dataset.open).showModal());
}

for (const dialog of document.querySelectorAll("dialog")) {
  dialog.addEventListener("click", event => {
    if (event.target !== dialog) return;
    const box = dialog.getBoundingClientRect();
    if (event.clientX < box.left || event.clientX > box.right ||
        event.clientY < box.top || event.clientY > box.bottom) dialog.close();
  });
}

for (const button of document.querySelectorAll("[data-copy]")) {
  const label = button.querySelector("span");
  const original = label.textContent;
  const icon = button.querySelector("use");
  let timer;
  button.addEventListener("click", async () => {
    const value = button.dataset.copy === "url" ? location.origin + location.pathname
      : document.getElementById("digest").textContent;
    try {
      await navigator.clipboard.writeText(value);
    } catch {
      window.prompt(original, value);
      return;
    }
    clearTimeout(timer);
    button.classList.add("success");
    label.textContent = "Copied!";
    icon.setAttribute("href", "#check");
    timer = setTimeout(() => {
      button.classList.remove("success");
      label.textContent = original;
      icon.setAttribute("href", "#link");
    }, 2000);
  });
}

const shots = Array.from(document.querySelectorAll(".strip img"));
const gallery = document.getElementById("gallery");
const preview = document.getElementById("preview");
const caption = gallery.querySelector(".pager p");
const [previous, next] = gallery.querySelectorAll(".pager button");
let current = 0;

function showShot(index) {
  current = (index + shots.length) % shots.length;
  preview.src = shots[current].src;
  preview.alt = shots[current].alt;
  caption.textContent = `${current + 1} / ${shots.length}  ·  ${preview.alt}`;
}

shots.forEach((shot, index) => {
  shot.closest("a").addEventListener("click", event => {
    if (event.ctrlKey || event.metaKey || event.shiftKey || event.altKey) return;
    event.preventDefault();
    showShot(index);
    gallery.showModal();
  });
});

previous.addEventListener("click", () => showShot(current - 1));
next.addEventListener("click", () => showShot(current + 1));
gallery.addEventListener("keydown", event => {
  if (event.key === "ArrowLeft") showShot(current - 1);
  if (event.key === "ArrowRight") showShot(current + 1);
});
let start;
preview.addEventListener("touchstart", event => { start = event.touches[0].clientX; });
preview.addEventListener("touchend", event => {
  const delta = start - event.changedTouches[0].clientX;
  if (Math.abs(delta) > 45) showShot(current + Math.sign(delta));
});
