"""Request bodies. Bad input is rejected here (422) before it reaches the coordinator."""
from typing import Literal

from pydantic import BaseModel, Field, model_validator

Zone = Literal["A", "B", "C"]


class PowerCutIn(BaseModel):
    zone: Zone
    in_s: float | None = Field(default=None, ge=0, description="start this many seconds from now")
    at: str | None = Field(default=None, pattern=r"^([01]?\d|2[0-3]):[0-5]\d$", description="start at HH:MM (next occurrence)")
    duration_s: float = Field(gt=0)

    @model_validator(mode="after")
    def _one_start(self):
        if (self.in_s is None) == (self.at is None):
            raise ValueError("give exactly one of in_s and at")
        return self


class ZonePowerIn(BaseModel):
    on: bool


class SettingsIn(BaseModel):
    precopy: bool | None = None
    lead_s: float | None = Field(default=None, ge=0)
