const install = document.getElementById('install');
const offline = document.getElementById('offline');
const standalone = matchMedia('(display-mode: standalone)');
let prompt;

function installed() {
    install.hidden = standalone.matches || navigator.standalone;
}
installed();
standalone.addEventListener('change', installed);
window.addEventListener('appinstalled', () => { install.hidden = true; });
window.addEventListener('beforeinstallprompt', event => {
    event.preventDefault();
    prompt = event;
});
install.onclick = async () => {
    if (!prompt) return document.getElementById('install-help').showModal();
    const invitation = prompt;
    prompt = undefined;
    await invitation.prompt();
};

if ('serviceWorker' in navigator) {
    navigator.serviceWorker.register('./sw.js', { updateViaCache: 'none' })
        .then(() => navigator.serviceWorker.ready)
        .then(registration => {
            if (registration.scope === new URL('./', location.href).href) {
                offline.textContent = 'Offline ready';
                offline.classList.add('ready');
            }
        }).catch(() => {
            // Opening files still works when storage or workers are blocked.
            offline.textContent = 'Offline storage unavailable';
        });
}
