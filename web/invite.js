"use strict";

const password = document.getElementById("password");
const toggle = document.getElementById("reveal");
toggle.hidden = false;
toggle.addEventListener("click", () => {
  const show = password.type === "password";
  password.type = show ? "text" : "password";
  toggle.setAttribute("aria-label", show ? "Hide password" : "Show password");
  password.focus();
});
