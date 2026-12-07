#pragma once

class QWidget;
class YouTubeMusicClient;

// Google sign-in for YouTube Music: the steps to make one's own Google Cloud client (once), its
// Client ID and secret, then the browser's consent page.
void runYouTubeSetup(YouTubeMusicClient *youtubeMusic, QWidget *parent = nullptr);
