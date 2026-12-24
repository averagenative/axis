## MODIFIED Requirements

### Requirement: A suggested list ranked by saving
For a chosen scope and profile revision the daemon SHALL make a list of the scope's video files that the estimator would convert with that revision, decided by the estimator's own loader and decision function (no other estimate), each with its size now, its estimated size after (low, middle, high; corrected from results as "Estimates corrected from results" says) and its saving, ranked by unit in the run's order (the largest estimated saving first unless another order was chosen), with the list's totals. The list SHALL be made by a job, a batch of files at a time, in one transaction, so that it appears whole and describes one moment; making it SHALL convert nothing.

#### Scenario: Ranked by saving
- **WHEN** a list is made of four movies the estimator would convert, with no result of their kind
- **THEN** they are listed by estimated saving, largest first, each with the estimator's own figures, and nothing is converted

#### Scenario: A file on a volume that is away
- **WHEN** the list is made while a volume is offline
- **THEN** its files that would be converted are in the list, and wait for the volume when the run reaches them

#### Scenario: A list job that ends without a list
- **WHEN** a run's list job fails or is cancelled
- **THEN** the run is marked as not listed, saying why, and nothing of it is kept

### Requirement: Real savings beside the estimates
A run SHALL show, for its files done, their size before, the estimate after and the real size after; and for its revision, over every finished conversion with an estimate, the same. Nothing of it SHALL be written into the estimator's model; a run's own estimates SHALL be corrected from the results of runs as "Estimates corrected from results" says.

#### Scenario: Real savings beside the estimates
- **WHEN** two files of a run are done
- **THEN** its summary shows their size before, their estimate and their real size, the revision's ratio over its finished conversions, and no calibration sample is added by the run

## ADDED Requirements

### Requirement: The order of the list
A person SHALL choose the order of a run's list when the run is planned, from three: the largest estimated saving first (the default); the fullest volume first, where the units on the volume with the least space available to a conversion (the figure the free-space check reads) when the list is made come first, the largest saving first on that volume, then the next fullest volume, a volume whose free space is not known last, and a unit that spans volumes counted on the one that holds most of its bytes; and the largest first, by the units' size now. Any other order SHALL be refused. The order SHALL be stored with the run and applied when the list is made, ties broken by the unit's key, so that the same files give the same order; the units' places SHALL be stored, so that the order holds across a restart and does not follow a later change of the volumes' free space. A series SHALL stay one unit, in episode order, in every order. Files added to the list later SHALL be ranked among themselves in the run's order, after the units there are. The order of a list SHALL NOT change once it is made; a run that has not started SHALL offer to plan the same files and profile again in another order, which SHALL make another run and leave this one as it is. A run of the same selection in another order SHALL be another run; in the same order, a second click SHALL be the same run. The run's page SHALL say the order. A run made before the order was a choice SHALL keep the order by saving.

#### Scenario: The fullest volume first
- **WHEN** a run of four movies on two volumes, the second with the least free space, is planned with the fullest volume first
- **THEN** the second volume's movies come first, the largest saving first, then the first volume's

#### Scenario: A volume whose free space is not known
- **WHEN** the same run is planned while the second volume's free space is not known
- **THEN** the first volume's movies come first and the second volume's last

#### Scenario: The order holds
- **WHEN** a run planned with the fullest volume first is started after the daemon started again and the other volume has become the fullest meanwhile
- **THEN** it asks for its files in the order its list was made in

#### Scenario: Another order is another run
- **WHEN** a person plans the same selection and profile again in another order while the first run has not started
- **THEN** a second run is made in that order, and the first stays ready in its own

#### Scenario: An order that is none
- **WHEN** a run is asked for with an order that is not one of the three
- **THEN** it is refused, saying to choose one of the orders offered, and nothing is stored

### Requirement: Estimates corrected from results
Each file listed SHALL keep its kind (the estimator's model version, the encoder family the estimate assumes, its picture's codec, the nearest of the model's picture sizes, and whether its picture's bits per pixel are below, about or above what is typical for that size and codec) and the model's uncalibrated estimate of its size after. When runs of the same revision have converted at least five files of that kind (done, as a trial or a replacement, or stopped because its output would not have been smaller than the file, which counts at the file's own size, each file counted once by its latest outcome, and a trial's result still counted when its run is switched to replacing), its estimate SHALL be its uncalibrated estimate times the ratio of those files' real sizes after to their uncalibrated estimates, never below 0 nor above its size now, with the low and high figures scaled alike; below five, its estimate SHALL be the model's. A file whose corrected estimate saves less than the profile's minimum saving SHALL be left out of the list as a file that would not shrink enough, as it is on the model's figure. A corrected estimate SHALL replace the model's for that file, not be applied on top of the model's own calibration, and the model's figure SHALL be kept beside it and shown. The order and the list's totals SHALL follow the corrected figures. The list SHALL say, for each file, whether its estimate is corrected from how many results or from the model, for each unit whether its files' estimates are corrected, all, some or none, and how many of the list's estimates are corrected. Files listed before kinds were kept SHALL keep their estimates and SHALL NOT be results. Nothing SHALL be written into the estimator's model. The projection of what a run has still to save SHALL take off the share of the revision's files whose conversion in a run ran to its end (done, failed, or not smaller by the minimum saving) that saved nothing, once there are at least five such files, counted as the results are (each file once, by its latest outcome), and SHALL say that share with its numbers; the share SHALL NOT be taken off a file converted as a trial, whose real saving is known; a file skipped for its own matter SHALL NOT count.

#### Scenario: Below five results
- **WHEN** a list is made of files of a kind that runs of the revision converted fewer than five of
- **THEN** each file's estimate is the model's, and its page says "from the model"

#### Scenario: Corrected from five results
- **WHEN** five episodes of one kind were converted by a run, each to 95% of its size, and a later run of the same revision lists a movie of that kind and one of another kind
- **THEN** the first movie's estimate is its uncalibrated estimate times the five's ratio of real size to uncalibrated estimate, with the model's figure kept beside it, and the second movie's estimate is the model's

#### Scenario: Corrected from files that would not have been smaller
- **WHEN** five movies of one kind were stopped by a run because their output would not have been smaller, and a later run of the same revision lists a new movie of that kind and one of another kind
- **THEN** the five are left out as remembered, the new movie of that kind is left out as a file that would not shrink enough, and the movie of another kind is listed

#### Scenario: The model's calibration is not counted twice
- **WHEN** the model is calibrated from samples after the results were made
- **THEN** the corrected estimate is the same as without the calibration, and the model's figure beside it is the calibrated one

#### Scenario: The encoder family
- **WHEN** five episodes were converted with the software encoder assumed, and a later list is made with the setting for NVENC
- **THEN** its estimates are the model's, and made again with the setting for software they are corrected

#### Scenario: A corrected estimate that saves too little
- **WHEN** five episodes of one kind were converted each to 95% of its size, and a later run lists a movie of that kind and one of another kind
- **THEN** the first movie is left out as one that would not shrink enough, and the second is listed

#### Scenario: Results survive the switch to replacing
- **WHEN** a run of trials is switched to replacing, and its trials' files wait to be replaced
- **THEN** the trials still count among the results and the share, and their real saving is still known

#### Scenario: One file once
- **WHEN** a file failed in one run and was converted in a later one of the same revision
- **THEN** it counts as one file converted, in the results and in the share

#### Scenario: The order follows the corrected figures
- **WHEN** a correction makes a movie's estimated saving smaller than another's
- **THEN** in the order by saving the other comes first, and in the order by size the larger still comes first

#### Scenario: Files that saved nothing
- **WHEN** of six files of a revision that ran to their end in runs, two failed and one was not smaller by the minimum saving, and another was skipped because its source changed
- **THEN** the projection takes half of what is still to come as saving nothing, and says that three of six saved nothing

### Requirement: The space on each volume
A run's page SHALL show, for each volume that holds files of its list (taken out aside): the volume's state; its size, used and free space as its last check found them (free now being the space a conversion may use, the figure the free-space check reads); the files the run may still convert on it within its caps and their estimated saving, corrected again from the results there are when the page is shown and less the share expected to save nothing; and, while the run can still ask for files, whether the volume is too full to convert on (the space available to a conversion is less than the next file there needs and the free-space floor), with both figures, in every order, without changing which files are converted; and its free space when the run is done, as free now plus the originals still in the recycle folder plus that saving; a file converted as a trial SHALL be counted at its real saving, and a run whose list is being made again SHALL show no figure of what is still to come. Once the run has started it SHALL also show what the run's replacements on that volume saved so far and the originals of those still in the recycle folder, with when the last of them is due to go. Every figure that is estimated SHALL say so. A volume that is not online or read-only, or whose space is not known, SHALL show no figure of space, saying it is not known. A run that finished, was cancelled or failed SHALL show nothing still to come. The page SHALL say when the space of a replaced original comes back: at once when originals are not kept, else after the time they are kept and the next tidy-up; that a run of trials frees no space until it replaces originals; and that a file being converted holds its output in the work area meanwhile. The projection SHALL take a bounded number of statements whatever the size of the list.

#### Scenario: Before the run starts
- **WHEN** a run of four movies on two volumes is ready
- **THEN** each volume is shown with its size, used and free space, two files to convert, their estimated saving, and its free space when done, as estimates

#### Scenario: While it runs
- **WHEN** one replacement of the run is done and its original waits in the recycle folder for two days
- **THEN** its volume shows what it saved, the original's size with when it is due to go, one file still to come, and its free space when done counting the original as removed

#### Scenario: A volume too full to convert on
- **WHEN** a volume has 100 GB available, and the next file the run asks for there needs its high estimate and a floor of 200 GB
- **THEN** its row says it is too full to convert on, with 100 GB free and the figure the next file needs, whatever the order, and the other volume's row does not

#### Scenario: A volume that is away
- **WHEN** a volume of the run is offline
- **THEN** it shows no free space, saying it is not known, and its files are still to come

#### Scenario: Space not known
- **WHEN** a volume's last check stored no size or free space
- **THEN** its row says "Not known yet" where its figures would be

#### Scenario: A run that ended
- **WHEN** a run is cancelled after a replacement
- **THEN** its volumes show what was saved and nothing still to come

### Requirement: A file that would not have been smaller is skipped
A run SHALL settle a file whose conversion was stopped because its output would not have been smaller than the file as skipped, with a reason of its own and the conversion's words, its result the file's own size. It SHALL count in neither the failures in a row nor the refusals in a row; the run SHALL still pause itself after `convert.run_failures` real failures in a row. A later list with the revision SHALL leave the file out as remembered, saying that it would not have been smaller with this version.

#### Scenario: Four in a row
- **WHEN** four files of a run in a row are stopped because their output would not have been smaller
- **THEN** each is skipped with that reason and the conversion's words, the run asks for the next file and does not pause, and its counts of failures and refusals in a row are 0

#### Scenario: Real failures still pause it
- **WHEN** three files of the same run then fail in a row
- **THEN** the run pauses itself for its failures

#### Scenario: Not listed again with the version
- **WHEN** a new run of the same revision is planned over the same files
- **THEN** the four are left out with the reason "Would not have been smaller with this version"

### Requirement: Files alike are skipped
A run SHALL skip a waiting file of a series or of a TV folder, without asking for its conversion, when at least two other files of the same series or folder and season and of the same kind were stopped with the run's revision because their output would not have been smaller, each at a bitrate (its size over its running time) of at least the waiting file's divided by 1.05. The file SHALL be skipped with a reason of its own that says how many files, of which season or folder, and the last of them, and how to try it anyway. It SHALL NOT be remembered: a person SHALL be able to convert it from its page. It SHALL count in neither row. A movie, a file of another season, a file of a clearly higher bitrate, and a file with a trial's result SHALL NOT be skipped so.

#### Scenario: One result is not enough
- **WHEN** one episode of a season is stopped as not smaller
- **THEN** the next episode of the season is asked for

#### Scenario: Two results
- **WHEN** a second episode of the season is stopped so
- **THEN** the waiting episodes of that season of the same kind at about their bitrate or lower are skipped, each saying the evidence, an episode of a bitrate more than 5% higher is asked for, and an episode of another season waits

#### Scenario: Tried anyway
- **WHEN** a person asks for the conversion of an episode skipped so from its page
- **THEN** it is asked for as any file

### Requirement: The files skipped as a run went
A run's page SHALL count the files of its list it skipped as it went, by their reason, with their size and what the reason means, each reason a link to a page of those files. Each file there SHALL show its name (a link to its page), its size, why it was skipped, and a link to its conversion; a file skipped as like files that would not have been smaller SHALL link to the conversions of the files it was skipped on; a file that is not remembered SHALL have a button to convert it anyway, which opens the single conversion's page with the run's revision and outcome; a remembered file SHALL say that a new version of the profile tries it again, with no button. The run's page SHALL cost no more statements for it.

#### Scenario: The run's report
- **WHEN** two files of a run were skipped as not smaller and one as like them
- **THEN** its page shows each reason with its count and size and what it means, and the page of each reason lists its files only, each with its words

#### Scenario: What it was skipped on
- **WHEN** the page of the files skipped as like files that would not have been smaller is opened
- **THEN** each file links to the conversions it was skipped on, by their file's name, and has a button to convert it anyway that opens the single conversion's page for that file with the run's version and outcome

#### Scenario: A remembered file
- **WHEN** the page of the files that would not have been smaller is opened
- **THEN** each file links to its conversion and says that a new version of the profile tries it again, and none has a button to convert it anyway

#### Scenario: An address not of the right form
- **WHEN** the page of a reason is asked for with a reason not of the right form
- **THEN** it is refused as a bad request
