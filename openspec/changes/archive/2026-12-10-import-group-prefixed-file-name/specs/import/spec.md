## ADDED Requirements

### Requirement: A file's name that begins with the grabbed release's group is read without it
When the title read from a video file's own name is not the title that the import is for, the import SHALL read that name once more without a leading `<group>-`, where `<group>` is the release group read from the name of the release grabbed for the import, compared without case, and SHALL accept the name when what is left reads as the title by the same checks, its year among them. It SHALL NOT take off any other first word, and SHALL take off nothing when no release name or no group is known. This SHALL hold for a film's file and for each video file of a series' download, whose episodes SHALL then be read from what is left. Every other check of the import SHALL apply as before, and a name that is still not the title's SHALL be refused with the reason read from the whole name.

#### Scenario: A film's file named by its group first
- **WHEN** Axis grabbed `Example.Movie.2010.1080p.WEB.H264-GRP` for Example Movie (2010), and its download holds one video file, `grp-example.movie.2010.en-1080p.mkv`
- **THEN** the import goes through by itself, and the file is placed as Example Movie (2010)

#### Scenario: The group in another case
- **WHEN** the file is `Grp-Example.Movie.2010.en-1080p.mkv`, or the release's group is written `grp` and the file begins with `GRP-`
- **THEN** the group is taken off as well, and the import goes through

#### Scenario: Another group in front
- **WHEN** the file is `oth-example.movie.2010.en-1080p.mkv`
- **THEN** the import is blocked: its name reads as another movie, "oth-example movie"

#### Scenario: No group known
- **WHEN** the grabbed release's name has no group, or the import has no release name
- **THEN** nothing is taken off the file's name, and `grp-example.movie.2010.en-1080p.mkv` is blocked as before

#### Scenario: The group, but another year
- **WHEN** the file is `grp-example.movie.1990.en-1080p.mkv`
- **THEN** the import is blocked: what is left is not Example Movie (2010)

#### Scenario: A title with a hyphen of its own
- **WHEN** the film is Man (2010), its grabbed release `Man.2010.1080p.WEB.H264-GRP`, and its file `Newt-Man.2010.1080p.WEB.H264-GRP.mkv`
- **THEN** nothing is taken off, since `Newt` is not the group, and the import is blocked as another movie, as before

#### Scenario: An episode's file named by its group first
- **WHEN** Axis grabbed `Example.Show.S01E02.1080p.WEB.H264-GRP` for Example Show, and its download holds `grp-example.show.s01e02.1080p.mkv`
- **THEN** the file is imported as S01E02, and a file of the same download named `oth-example.show.s01e03.1080p.mkv` is left, with its reason
