## ADDED Requirements

### Requirement: Files Axis is not sure of, by choice
The setting `convert.unsure` SHALL be off by default and changed on the Settings page only. While it is on, a scan type that is not known, HDR that is uncertain, and facts that are missing or do not add up SHALL NOT keep a file from being listed or planned. A file the estimate cannot size SHALL be counted at its own size.

#### Scenario: Not known to be progressive
- **WHEN** the setting is on and the probe could not tell whether a file's picture is interlaced
- **THEN** the file is listed and planned as progressive

#### Scenario: A 10-bit picture with no colour signalling
- **WHEN** the setting is on and a file's 10-bit picture has no transfer and no HDR metadata
- **THEN** it is listed and planned as SDR

#### Scenario: PQ without whole metadata
- **WHEN** the setting is on and a file's HDR is uncertain, its transfer is PQ and its HDR10 metadata is not whole
- **THEN** it is planned as HDR10 without that metadata

#### Scenario: Facts that do not add up
- **WHEN** the setting is on and a file's recorded bitrates do not fit its size
- **THEN** it is listed at its own size

#### Scenario: Off
- **WHEN** the setting is off
- **THEN** every check before converting is made as before

### Requirement: What Axis is sure of still refuses
While `convert.unsure` is on and `convert.no_checks` is off, Dolby Vision and HDR10+ SHALL be refused as they are without it, whether or not their signalling is whole, and dynamic HDR metadata of a kind Axis does not know SHALL be refused as HDR10+. Interlaced pictures, HDR a profile would tone-map to SDR, what the output cannot carry, a codec without figures, a better codec, already efficient, would not shrink, other hard links, and files not probed or offline SHALL still be refused, and every check after the encode SHALL be made as before.

#### Scenario: Dolby Vision profile 5
- **WHEN** the setting is on and a file is Dolby Vision without a compatible base layer
- **THEN** it is left out as Dolby Vision

#### Scenario: HDR10+ whose signalling is not whole
- **WHEN** the setting is on and a file's HDR10+ is uncertain
- **THEN** it is left out as HDR10+

#### Scenario: A doubt, and already efficient
- **WHEN** the setting is on and a file whose facts do not add up is known to be already efficient
- **THEN** it is left out as already efficient

### Requirement: No checks decides alone
While `convert.no_checks` is on, `convert.unsure` SHALL change nothing about which files are converted or how.

#### Scenario: Both on
- **WHEN** both settings are on
- **THEN** each file is decided, sized and planned as with `convert.no_checks` alone

### Requirement: Left out for a doubt before the setting was on
A standing run SHALL look again, at its next look, at each file it left out after its list was made for a reason `convert.unsure` lifts, once that setting is on, and decide it as it is now. It SHALL NOT look again at a file it then leaves out for another reason, nor at a file of its first list.

#### Scenario: Not known to be progressive, then the setting is switched on
- **WHEN** a standing run left out a new file as not known to be progressive, and the setting is then switched on
- **THEN** its next look adds the file, and the exclusion goes

#### Scenario: Left out for another reason
- **WHEN** such a file is also already efficient
- **THEN** the next look leaves it out as already efficient, and the looks after that do not look at it
