const bgMusic = document.getElementById("bgMusic");
const bgMusicBtn = document.getElementById("musicBtn");
const bgMusicImg = document.getElementById("musicImg");
const musicOn = 'media/nanosong2.png';
const musicOff = 'media/nanosong1.png';
const musicVol = 0.1;
var musicTime = 0;

bgMusic.volume = musicVol;

bgMusicBtn.addEventListener('click', () => {
  if (bgMusic.paused) {
    bgMusic.play();

    bgMusicImg.src = musicOn;
  } else {
    bgMusic.pause();

    bgMusicImg.src = musicOff;
  }
})

const messageInput = document.getElementById("message");
const validationStatus = document.getElementById("validationStatus");
const submitBtn = document.getElementById("submitBtn");

function isValidMessage(text) {
    return (
        text.trim().length > 0 &&
        text.length <= 200 &&
        !/[^\x20-\x7E\n]/.test(text)
    );
}

function validateInput() {
    const text = messageInput.value;

    if (text.length === 0) {
        validationStatus.textContent = "";
        submitBtn.disabled = true;
    } else if (isValidMessage(text)) {
        validationStatus.textContent = "valid message!";
        validationStatus.style.color = "green";
        submitBtn.disabled = false;
    } else {
        validationStatus.textContent = "hey, ASCII only! 1-200 characters.";
        validationStatus.style.color = "red";
        submitBtn.disabled = true;
    }
}

messageInput.addEventListener("input", validateInput);

validateInput();