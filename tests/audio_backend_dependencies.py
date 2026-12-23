"""The standard LGPL media kit must actually contain its audio decoders."""
import importlib.util
from pathlib import Path
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("visual_bootstrap", ROOT / "tools/bootstrap_dependencies.py")
bootstrap = importlib.util.module_from_spec(spec)
spec.loader.exec_module(bootstrap)


class AudioBackendDependencies(unittest.TestCase):
    def test_common_audio_and_opus_dependency_are_explicit(self):
        for system in ("Darwin", "Linux", "Windows"):
            with self.subTest(system=system):
                flags = bootstrap.ffmpeg_configure_flags(Path("/source/configure"), Path("/prefix"), system)
                values = {}
                for option in flags:
                    if option.startswith("--enable-") and "=" in option:
                        key, value = option.split("=", 1)
                        values[key] = set(value.split(","))
                self.assertTrue({"aac", "ac3", "eac3", "alac", "flac", "mp3", "opus", "vorbis",
                                 "pcm_u8", "pcm_s16le", "pcm_s24le", "pcm_s32le", "pcm_f32le", "pcm_f64le"}
                                <= values["--enable-decoder"])
                encoder_flags = [flag for flag in flags if flag.startswith("--enable-encoder=")]
                self.assertTrue(any("aac" in flag.split("=", 1)[1].split(",") for flag in encoder_flags))
                self.assertTrue({"wav", "mp3", "flac", "ogg", "aac", "mov", "matroska", "avi"}
                                <= values["--enable-demuxer"])
                self.assertIn("--enable-swresample", flags)
                self.assertNotIn("--enable-gpl", flags)
                self.assertNotIn("--enable-nonfree", flags)

    def test_openh264_metadata_follows_its_relocated_prefix(self):
        with tempfile.TemporaryDirectory() as directory:
            prefix = Path(directory) / "kit"
            pc = prefix / "lib/pkgconfig/openh264.pc"
            pc.parent.mkdir(parents=True)
            pc.write_text(f"prefix={prefix}\nlibdir={prefix}/lib\nincludedir={prefix}/include\n"
                          "Libs: -L${libdir} -lopenh264\n")
            bootstrap.relocate_pkgconfig(pc, prefix)
            self.assertEqual(pc.read_text(), "prefix=${pcfiledir}/../..\nlibdir=${prefix}/lib\n"
                             "includedir=${prefix}/include\nLibs: -L${libdir} -lopenh264\n")
            pc.write_text(f"prefix={prefix}\nlibdir={prefix / 'lib'}\nincludedir={prefix / 'include'}\n")
            bootstrap.relocate_pkgconfig(pc, prefix)
            self.assertEqual(pc.read_text(), "prefix=${pcfiledir}/../..\nlibdir=${prefix}/lib\nincludedir=${prefix}/include\n")


if __name__ == "__main__":
    unittest.main()
