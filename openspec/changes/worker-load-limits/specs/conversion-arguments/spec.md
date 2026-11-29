## ADDED Requirements

### Requirement: The order of encoder families
The order in which a conversion tries encoder families SHALL be a setting, `convert.encoder_order` (**Order of encoder families**): family names separated by commas. Of the families the profile lists, those the setting names SHALL be tried first, in its order, and the others after them, in the profile's order. A family the profile does not list SHALL NOT be tried. Empty, the default, SHALL be each profile's own order. A value that names anything but software, nvenc and vaapi, or names a family twice, SHALL be refused with a message that names the setting and the place of the wrong name and does not repeat the value. The estimates SHALL NOT follow the setting.

#### Scenario: Nothing set
- **WHEN** the order is empty
- **THEN** every profile's families are tried in the profile's order, and the plan is the one chosen without the setting

#### Scenario: Hardware first
- **WHEN** the order is "nvenc, vaapi, software" and a worker that measured libx265 and hevc_nvenc as usable takes a conversion with a built-in profile
- **THEN** the plan uses hevc_nvenc

#### Scenario: One that cannot is passed over
- **WHEN** the order puts NVENC first and the worker's NVENC encoder was not shown able to make the output
- **THEN** the next family in the order is used

#### Scenario: A family the profile does not allow
- **WHEN** the order names nvenc and the profile lists software only
- **THEN** only software is tried

#### Scenario: An unknown family
- **WHEN** an administrator saves "nvenc, quicksync"
- **THEN** it is refused with "Order of encoder families (convert.encoder_order) must name only the encoder families software, nvenc and vaapi, separated by commas: name 2 is none of them", and the order stays as it was

### Requirement: A machine's load options
The machine that runs a plan's vector MAY add load options to it, and only these: in one place after the global options, `-filter_threads N`, `-threads N` for the input's decoders, and `-hwaccel cuda` for an NVENC encoder or `-hwaccel vaapi` for a VA-API encoder on its device, with N from 1 to 64; and a software encoder's threads where the builder writes them, the smaller number kept where the vector has one. The load options SHALL NOT change the plan, nor anything the checks compare an output with. A vector given to a worker SHALL carry none, and a worker SHALL refuse one that does. With no limit the vector SHALL be the builder's, argument for argument.

#### Scenario: Nothing limited
- **WHEN** a vector is run with no limit
- **THEN** it is the builder's vector, argument for argument, for every target and encoder family

#### Scenario: Threads
- **WHEN** a vector of x265 is limited to 4 threads
- **THEN** it has `-filter_threads 4 -threads 4` before the input and `pools=4` in x265's parameters, and without the load options it is the builder's vector made with 4 threads

#### Scenario: The GPU for its own encoder only
- **WHEN** GPU decoding is asked for a software encoder's vector
- **THEN** no `-hwaccel` is added

#### Scenario: Given with load options
- **WHEN** a worker is given a vector that has `-hwaccel cuda` before its input
- **THEN** it refuses the vector without running anything
