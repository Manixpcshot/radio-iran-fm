use std::os::windows::fs::MetadataExt;
use std::path::{Path, PathBuf};
use std::sync::mpsc::{channel, Sender};
use std::sync::{Arc, Mutex};
use windows::core::{Interface, Result, HSTRING};
use windows::Foundation::TypedEventHandler;
use windows::Media::Core::MediaSource;
use windows::Media::Playback::{
    CurrentMediaPlaybackItemChangedEventArgs, IMediaPlaybackSource, MediaPlaybackItem,
    MediaPlaybackItemFailedEventArgs, MediaPlaybackList, MediaPlayer,
};
use windows::Storage::{IStorageFile, StorageFile};
use windows::Win32::System::WinRT::{RoInitialize, RoUninitialize, RO_INIT_MULTITHREADED};
use windows_sys::Win32::Storage::FileSystem::FILE_ATTRIBUTE_REPARSE_POINT;

type CurrentTitle = Arc<Mutex<Option<String>>>;

pub struct Player {
    tuned: Sender<bool>,
    current: CurrentTitle,
}

impl Player {
    pub fn start(folder: PathBuf) -> Self {
        let (send, receive) = channel();
        let current = CurrentTitle::default();
        let titles = Arc::clone(&current);
        std::thread::spawn(move || {
            let result = with_media_apartment(|| {
                let player = MediaPlayer::new()?;
                player.CommandManager()?.SetIsEnabled(false)?;
                player.SetVolume(0.55)?;
                let mut loaded = false;
                while let Ok(mut tuned) = receive.recv() {
                    if let Some(latest) = receive.try_iter().last() {
                        tuned = latest;
                    }
                    if tuned && !loaded {
                        let list = playlist(&folder, Arc::clone(&titles))?;
                        let count = list.Items()?.Size()?;
                        if count == 0 {
                            crate::log("No MP3 files found. Add songs to the music folder and tune in again.");
                            continue;
                        }
                        player.SetSource(&list.cast::<IMediaPlaybackSource>()?)?;
                        loaded = true;
                        crate::log(&format!("Loaded {count} MP3 track(s)"));
                    }
                    let result = if tuned { player.Play() } else { player.Pause() };
                    if let Err(error) = result {
                        crate::log(&format!("Playback error: {error}"));
                    }
                }
                let _ = player.Close();
                Ok(())
            });
            if let Err(error) = result {
                crate::log(&format!("Windows media player error: {error}"));
            }
        });
        Self {
            tuned: send,
            current,
        }
    }

    pub fn set_tuned(&self, tuned: bool) {
        let _ = self.tuned.send(tuned);
    }

    pub fn current_title(&self) -> Option<String> {
        self.current.lock().ok()?.clone()
    }
}

fn with_media_apartment<T>(body: impl FnOnce() -> Result<T>) -> Result<T> {
    unsafe { RoInitialize(RO_INIT_MULTITHREADED)? };
    struct Apartment;
    impl Drop for Apartment {
        fn drop(&mut self) {
            unsafe { RoUninitialize() };
        }
    }
    let _apartment = Apartment;
    body()
}

fn scan_mp3(folder: &Path) -> Vec<PathBuf> {
    let mut tracks = Vec::new();
    let mut folders = vec![folder.to_path_buf()];
    while let Some(folder) = folders.pop() {
        let Ok(entries) = std::fs::read_dir(folder) else {
            continue;
        };
        for entry in entries.flatten() {
            let Ok(metadata) = entry.metadata() else {
                continue;
            };
            if metadata.file_attributes() & FILE_ATTRIBUTE_REPARSE_POINT != 0 {
                continue;
            }
            let path = entry.path();
            if metadata.is_dir() {
                folders.push(path);
            } else if metadata.is_file()
                && path
                    .extension()
                    .is_some_and(|ext| ext.eq_ignore_ascii_case("mp3"))
            {
                tracks.push(path);
            }
        }
    }
    tracks.sort();
    tracks
}

fn track_title(path: &Path) -> String {
    path.file_stem()
        .unwrap_or_default()
        .to_string_lossy()
        .into_owned()
}

fn playlist(folder: &Path, current: CurrentTitle) -> Result<MediaPlaybackList> {
    let list = MediaPlaybackList::new()?;
    let items = list.Items()?;
    let mut titles = Vec::new();
    for path in scan_mp3(folder) {
        let append = || -> Result<()> {
            let file =
                StorageFile::GetFileFromPathAsync(&HSTRING::from(path.as_os_str()))?.get()?;
            let source = MediaSource::CreateFromStorageFile(&file.cast::<IStorageFile>()?)?;
            items.Append(&MediaPlaybackItem::Create(&source)?)
        };
        match append() {
            Ok(()) => titles.push(track_title(&path)),
            Err(error) => crate::log(&format!("Skipped {}: {error}", path.display())),
        }
    }
    list.CurrentItemChanged(&TypedEventHandler::<
        MediaPlaybackList,
        CurrentMediaPlaybackItemChangedEventArgs,
    >::new(move |list, _| {
        let title = list
            .as_ref()
            .and_then(|list| list.CurrentItemIndex().ok())
            .and_then(|index| titles.get(index as usize))
            .cloned();
        if let Ok(mut active) = current.lock() {
            *active = title;
        }
        Ok(())
    }))?;
    list.SetAutoRepeatEnabled(true)?;
    list.ItemFailed(&TypedEventHandler::<
        MediaPlaybackList,
        MediaPlaybackItemFailedEventArgs,
    >::new(|_, event| {
        let error = event
            .as_ref()
            .and_then(|event| event.Error().ok())
            .and_then(|error| error.ExtendedError().ok());
        crate::log(&format!("Windows could not decode a track: {error:?}"));
        if let Some(item) = event.as_ref().and_then(|event| event.Item().ok()) {
            let _ = item.SetIsDisabledInPlaybackList(true);
        }
        Ok(())
    }))?;
    Ok(list)
}

#[cfg(test)]
mod tests {
    use super::*;
    use windows::Media::Playback::MediaPlaybackState;

    #[test]
    fn scans_mp3_recursively_and_accepts_persian_names() {
        let root = std::env::temp_dir().join(format!("radio-iran-fm-{}", std::process::id()));
        let subfolder = root.join("موسیقی");
        std::fs::create_dir_all(&subfolder).unwrap();
        let song = subfolder.join("آهنگ.MP3");
        std::fs::write(&song, []).unwrap();
        std::fs::write(root.join("readme.txt"), []).unwrap();
        assert_eq!(scan_mp3(&root), [song.clone()]);
        assert_eq!(track_title(&song), "آهنگ");
        assert_eq!(track_title(Path::new("Artist - Song.mp3")), "Artist - Song");
        std::fs::remove_file(song).unwrap();
        std::fs::remove_file(root.join("readme.txt")).unwrap();
        std::fs::remove_dir(subfolder).unwrap();
        std::fs::remove_dir(root).unwrap();
    }

    // Run explicitly with an absolute path to a directory of decodable MP3 files.
    #[test]
    #[ignore]
    fn windows_decodes_and_pauses_mp3() {
        let folder = PathBuf::from(std::env::var_os("RADIO_IRAN_TEST_MUSIC").unwrap());
        with_media_apartment(|| {
            let current = CurrentTitle::default();
            let expected: Vec<String> = scan_mp3(&folder)
                .iter()
                .map(|path| track_title(path))
                .collect();
            let list = playlist(&folder, Arc::clone(&current))?;
            assert!(list.Items()?.Size()? > 0);
            let player = MediaPlayer::new()?;
            player.SetVolume(0.0)?;
            player.SetSource(&list.cast::<IMediaPlaybackSource>()?)?;
            player.Play()?;
            let session = player.PlaybackSession()?;
            let wait_for = |state| {
                let until = std::time::Instant::now() + std::time::Duration::from_secs(8);
                while std::time::Instant::now() < until {
                    if session.PlaybackState().ok() == Some(state) {
                        return;
                    }
                    std::thread::sleep(std::time::Duration::from_millis(25));
                }
                panic!("expected {state:?}, found {:?}", session.PlaybackState());
            };
            wait_for(MediaPlaybackState::Playing);
            let verify_title = |index: usize| {
                let until = std::time::Instant::now() + std::time::Duration::from_secs(8);
                while std::time::Instant::now() < until {
                    if current.lock().unwrap().as_deref() == Some(expected[index].as_str()) {
                        println!("Decoded MP3 title: {}", expected[index]);
                        return;
                    }
                    std::thread::sleep(std::time::Duration::from_millis(25));
                }
                panic!(
                    "expected {:?}, found {:?}",
                    expected[index],
                    current.lock().unwrap()
                );
            };
            verify_title(0);
            if expected.len() > 1 {
                list.MoveTo(1)?;
                verify_title(1);
            }
            player.Pause()?;
            wait_for(MediaPlaybackState::Paused);
            player.Close()
        })
        .unwrap();
    }
}
