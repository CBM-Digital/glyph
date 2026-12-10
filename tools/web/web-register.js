// The game can still run from a plain HTTP server on the local network.
if (window.isSecureContext && "serviceWorker" in navigator) {
  async function prepareOfflinePlay() {
    const response = await fetch("./offline-version.json", {cache: "no-store"});
    if (!response.ok) throw new Error("Cannot read the offline release version");
    const {version} = await response.json();
    await navigator.serviceWorker.register("./web-offline.js?v=" + encodeURIComponent(version));
  }
  window.addEventListener("load", () => {
    prepareOfflinePlay().catch(error => console.warn("Offline setup unavailable", error));
  });
}
