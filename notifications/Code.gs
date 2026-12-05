function sendTestEmail() {
  const { ALERT_TO } = PropertiesService.getScriptProperties().getProperties();
  if (!ALERT_TO) throw new Error("Set ALERT_TO in Script properties first.");

  MailApp.sendEmail(
    ALERT_TO,
    "PawNest test notification",
    "Your PawNest email setup is working."
  );
}

function checkPawNest() {
  const lock = LockService.getScriptLock();
  if (!lock.tryLock(1000)) return;

  try {
    const store = PropertiesService.getScriptProperties();
    const config = store.getProperties();

    for (const key of [
      "DATABASE_URL", "FIREBASE_API_KEY", "NOTIFIER_EMAIL",
      "NOTIFIER_PASSWORD", "ALERT_TO"
    ]) {
      if (!config[key]) throw new Error("Missing Script property: " + key);
    }

    // The first run starts watching from now and skips older records.
    if (!config.LAST_UPLOADED_AT) {
      store.setProperties({
        LAST_UPLOADED_AT: String(Date.now()),
        VENTILATION_ACTIVE: "false"
      });
      return;
    }

    const token = getFirebaseToken_(config);
    const startAt = Number(config.LAST_UPLOADED_AT) + 1;
    const baseUrl = config.DATABASE_URL.replace(/\/+$/, "");
    const url = baseUrl + "/pawnest/gateway1/history.json" +
      "?orderBy=" + encodeURIComponent('"uploadedAt"') +
      "&startAt=" + startAt + "&limitToFirst=200" +
      "&auth=" + encodeURIComponent(token);

    const response = UrlFetchApp.fetch(url, { muteHttpExceptions: true });
    if (response.getResponseCode() !== 200) {
      throw new Error("Firebase history read failed: HTTP " + response.getResponseCode());
    }

    const records = Object.values(JSON.parse(response.getContentText()) || {})
      .filter(row => Number.isFinite(row.uploadedAt))
      .sort((a, b) => a.uploadedAt - b.uploadedAt);

    let wasActive = config.VENTILATION_ACTIVE === "true";

    for (const row of records) {
      const active = row.occupied === true &&
        row.fanOn === true &&
        row.fanAutomatic === true &&
        row.demoMode === false;

      if (active && !wasActive) {
        const temperature = Number.isFinite(row.temperatureC)
          ? row.temperatureC.toFixed(1) + " °C"
          : "unavailable";

        MailApp.sendEmail(
          config.ALERT_TO,
          "PawNest: Automatic ventilation started",
          "The bed is occupied and the fan switched on in Auto mode.\n" +
          "Measured temperature: " + temperature
        );
      }

      store.setProperties({
        LAST_UPLOADED_AT: String(row.uploadedAt),
        VENTILATION_ACTIVE: String(active)
      });
      wasActive = active;
    }
  } finally {
    lock.releaseLock();
  }
}

function getFirebaseToken_(config) {
  const cache = CacheService.getScriptCache();
  const cachedToken = cache.get("firebaseIdToken");
  if (cachedToken) return cachedToken;

  const url = "https://identitytoolkit.googleapis.com/v1/accounts:signInWithPassword?key=" +
    encodeURIComponent(config.FIREBASE_API_KEY);

  const response = UrlFetchApp.fetch(url, {
    method: "post",
    contentType: "application/json",
    payload: JSON.stringify({
      email: config.NOTIFIER_EMAIL,
      password: config.NOTIFIER_PASSWORD,
      returnSecureToken: true
    }),
    muteHttpExceptions: true
  });

  if (response.getResponseCode() !== 200) {
    throw new Error("Firebase notifier sign-in failed: HTTP " + response.getResponseCode());
  }

  const token = JSON.parse(response.getContentText()).idToken;
  cache.put("firebaseIdToken", token, 3000);
  return token;
}