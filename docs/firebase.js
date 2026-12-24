    import { initializeApp } from
        "https://www.gstatic.com/firebasejs/11.10.0/firebase-app.js";

    import { getDatabase, ref, push, serverTimestamp } from
        "https://www.gstatic.com/firebasejs/11.10.0/firebase-database.js";

    import { getAuth, signInAnonymously } from
        "https://www.gstatic.com/firebasejs/11.10.0/firebase-auth.js";

    const firebaseConfig = {
        apiKey: "AIzaSyAmQJG39LnWxOkqHiEVClGOHBc_BeM0NHI",
        authDomain: "ita-bag.firebaseapp.com",
        databaseURL: "https://ita-bag-default-rtdb.asia-southeast1.firebasedatabase.app",
        projectId: "ita-bag",
        storageBucket: "ita-bag.firebasestorage.app",
        messagingSenderId: "417365573424",
        appId: "1:417365573424:web:edc5cddaeb066b34a152f5",
        measurementId: "G-55R6TT46VE"
    };

    const app = initializeApp(firebaseConfig);
    const db = getDatabase(app);
    const auth = getAuth(app);

    const form = document.getElementById("messageForm");
    const status = document.getElementById("status");

    form.addEventListener("submit", async (event) => {
        event.preventDefault();

        const text = document
            .getElementById("message")
            .value.trim();

        if (!isValidMessage(messageInput.value)) {
            status.textContent = "invalid frickin message, bub.";
            return;
        }

        try {
            if (!auth.currentUser) {
                await signInAnonymously(auth);
            }

            await push(ref(db, "messages"), {
                text: text,
                createdAt: serverTimestamp(),
                uid: auth.currentUser.uid
            });

            status.textContent = "sent! thamk u!";
            form.reset();
            validateInput();

        } catch (error) {
            status.textContent = error.message;
        }
    });

    // agh! My first time making a backend since 2024 (ans it was reallyyy insecure...) there's some security flaws here probably...
